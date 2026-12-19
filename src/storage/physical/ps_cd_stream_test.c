/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_optical_media.h"
#include "ps_optical_channel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define proc_id _getpid
#else
#include <unistd.h>
#define proc_id getpid
#endif

#define CHECK(x) do { if(!(x)) {fprintf(stderr,"CD stream test %d: %s\n",__LINE__,#x); exit(1);} } while(0)
enum { NS=67, MAP=PS_CD_CHANNEL_BYTES, CELLS=PS_CD_CHANNEL_BITS };

static unsigned pattern(unsigned lba,uint8_t *sector)
{
    unsigned bytes=lba<24 ? 2048 : lba<40 ? 2352 : 2448;
    uint32_t v=lba+123;
    for(unsigned i=0;i<bytes;i++) {
        v=1664525u*v+1013904223u;
        sector[i]=(uint8_t)(v>>24);
    }
    return bytes;
}

/* Replace two symbols by different valid EFM words. These are
 * unknown-location errors, rather than flagged erasures. */
static void replace_word(uint8_t *map,unsigned pos)
{
    unsigned old=0;
    for(unsigned j=0;j<14;j++)
        old=(old<<1)|!!(map[(pos+j)>>3]&(128u>>((pos+j)&7)));
    unsigned word=old==0x1220 ? 0x2100 : 0x1220;
    for(unsigned j=0;j<14;j++) {
        unsigned mask=128u>>((pos+j)&7);
        if(word&(8192u>>j)) map[(pos+j)>>3]|=(uint8_t)mask;
        else map[(pos+j)>>3]&=(uint8_t)~mask;
    }
}

static ps_86o *build(const char *path,ps_86o *base)
{
    const int altered=base!=NULL;
    const ps_86o_track tracks[]={{1,1,4,0,24,2048,0},
                                {2,1,0,24,16,2352,2},
                                {3,1,0,40,NS-40,2448,1}};
    ps_86o *w=ps_86o_create(path,PS_CD,tracks,3);
    CHECK(w);
    for(unsigned lba=0;lba<NS;lba++) {
        uint8_t input[2448];
        unsigned size=pattern(lba,input);
        const ps_86o_defect loss={0,CELLS,0,0};
        const ps_86o_defect frame={588*48,588,0,0};
        const ps_86o_defect *damage=!altered ? NULL : lba==32 ? &loss : lba==12 ? &frame : NULL;
        /* Change the last input frame before a track and DSV boundary.
         * Its 108-frame delay reaches two physical sectors ahead. */
        if(altered && lba==23) input[2047]^=1;
        if(altered && lba==17) {
            uint8_t map[MAP];
            CHECK(ps_86o_transitions(base,lba,0,map,MAP)==CELLS);
            for(unsigned f=10;f<30;f++) {
                replace_word(map,f*588+44+17);
                replace_word(map,f*588+44+51);
            }
            CHECK(ps_86o_append(w,input,size,NULL,0,map,CELLS));
        } else CHECK(ps_86o_append(w,input,size,damage,!!damage,NULL,0));
    }
    CHECK(ps_86o_finish(w));
    ps_86o *o=ps_86o_open(path);
    CHECK(o);
    return o;
}

static void runs(const uint8_t *packed)
{
    unsigned gap=0, sync=0;
    for(unsigned i=0;i<CELLS+23;i++) {
        unsigned k=i%CELLS;
        unsigned v=!!(packed[k>>3]&(128u>>(k&7)));
        gap++;
        if(v) {
            CHECK(!i || (gap>=3 && gap<=11));
            gap=0;
        }
        sync=((sync<<1)|v)&0xffffff;
        CHECK((sync==0x801002)==(i%588==23));
    }
}

static void recovered(ps_86o *im,unsigned lba,int full)
{
    uint8_t input[2448], out[2448];
    unsigned bytes=pattern(lba,input);
    CHECK(ps_86o_readback(im,lba,full,out,sizeof out)==bytes);
    CHECK(!memcmp(input,out,bytes));
}

int main(void)
{
    char clean[100], altered[100];
    snprintf(clean,sizeof clean,"cd-stream-clean-%lu.86o",(unsigned long)proc_id());
    snprintf(altered,sizeof altered,"cd-stream-damage-%lu.86o",(unsigned long)proc_id());
    ps_86o *a=build(clean,NULL), *b=build(altered,a);
    uint8_t x[MAP],y[MAP];
    CHECK(ps_86o_transitions(a,31,0,x,MAP)==CELLS);
    for(unsigned i=0;i<NS;i++) {
        recovered(a,i,1);
        CHECK(ps_86o_transitions(a,i,0,y,MAP)==CELLS);
        runs(y);
        if(i==31) CHECK(!memcmp(x,y,MAP));
    }
    for(unsigned i=0;i<NS;i++) recovered(a,(i*43)%NS,1);
    /* The only F1 data change is in 23. An adjacent physical track
     * must carry its symbols, including across the DSV checkpoint. */
    for(unsigned i=22;i<=25;i++) {
        CHECK(ps_86o_transitions(a,i,0,x,MAP)==CELLS);
        CHECK(ps_86o_transitions(b,i,0,y,MAP)==CELLS);
        if(i==22) CHECK(!memcmp(x,y,MAP));
        if(i>=24) CHECK(memcmp(x,y,MAP));
    }
    for(int full=0;full<=1;full++) {
        /* Recover one completely missing channel frame via C2. */
        recovered(b,11,full);
        recovered(b,12,full);
        recovered(b,16,full);
        recovered(b,17,full);
        recovered(b,29,full);
        recovered(b,33,full);
        /* Physical 32 is dark. Logical 31 depends on it. */
        memset(x,0x33,sizeof x);
        CHECK(!ps_86o_readback(b,31,full,x,sizeof x) && x[0]==0x33);
        CHECK(!ps_86o_readback(b,32,full,x,sizeof x) && x[0]==0x33);
    }
    CHECK(!ps_86o_transitions(a,NS,0,x,MAP));
    CHECK(!ps_86o_transitions(a,0,0,x,MAP-1));
    ps_86o_close(a);
    ps_86o_close(b);
    CHECK(!remove(clean) && !remove(altered));
    puts("continuous CD channel checks passed");
    return 0;
}
