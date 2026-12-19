/* SPDX-License-Identifier: GPL-2.0-or-later
 * Native angular regression. No sectors, codec, ROM or host image.
 */
#include "physical_track.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"%s line %d: %s\n",__func__,__LINE__,#x); exit(1); } }while(0)
#define U (PS_TURN/64)
#define MAX_SCAN 128
typedef struct trace {
    ps_window w;
    ps_domain d[MAX_SCAN];
} trace;

static ps_gate gate(uint64_t at,uint64_t length)
{
    ps_gate g={.start=at,.length=length,.powered=length,
               .current_ma=35,.coercive_ma=11,.rise_ns=14,.rpm=3600,.now=0x789abcdeu};
    return g;
}

static trace scan(ps_platter *p,unsigned c,unsigned h,uint64_t start,uint64_t length)
{
    trace a={0};
    CHECK(ps_platter_scan(p,c,h,start,length,a.d,MAX_SCAN,&a.w));
    for(unsigned i=0;i<a.w.count;i++){
        CHECK(a.d[i].at<length);
        if(i)CHECK(a.d[i-1].at<a.d[i].at);
    }
    return a;
}

/* Level immediately before the angular coordinate. */
static int level(ps_platter *p,unsigned c,unsigned h,uint64_t at)
{
    return scan(p,c,h,at,1).w.initial;
}

static void equal_trace(const trace *a,const trace *b)
{
    CHECK(a->w.count==b->w.count && a->w.initial==b->w.initial && a->w.passes==b->w.passes);
    for(unsigned j=0;j<a->w.count;j++){
        const ps_domain *x=a->d+j,*y=b->d+j;
        CHECK(x->at==y->at && x->level==y->level && x->width==y->width && x->born==y->born);
    }
}

/* The split must be invisible even if it is the index, a storage tile
 * boundary, or the exact coordinate of a reversal. */
static void partition(ps_platter *p,unsigned c,unsigned h,uint64_t start,uint64_t split)
{
    trace full=scan(p,c,h,start,PS_TURN);
    trace a=scan(p,c,h,start,split),b=scan(p,c,h,start+split,PS_TURN-split);
    CHECK(full.w.initial==a.w.initial);
    CHECK((a.w.count?a.d[a.w.count-1].level:a.w.initial)==b.w.initial);
    CHECK(a.w.count+b.w.count==full.w.count);
    for(unsigned i=0;i<full.w.count;i++){
        int after=i>=a.w.count;
        ps_domain d=after?b.d[i-a.w.count]:a.d[i];
        CHECK(d.at+(after?split:0)==full.d[i].at && d.level==full.d[i].level);
    }
    if(full.w.count)CHECK(full.w.initial==full.d[full.w.count-1].level);
}

static void wrap(void)
{
    ps_platter *p=ps_platter_open(NULL,4,2,1,0,NULL,NULL);
    CHECK(p);
    ps_gate g=gate(PS_TURN-U+13,2*U);
    ps_domain d[]={{U/2,24001,124,0},{U+133,-19257,7,0},{U+134,30001,61,0}};
    CHECK(ps_platter_write(p,1,0,&g,d,3));
    CHECK(level(p,1,0,0)==24001);
    CHECK(level(p,1,0,147)==-19257 && level(p,1,0,148)==30001);
    CHECK(level(p,1,0,2*U)==0);
    trace t=scan(p,1,0,g.start+3*PS_TURN,g.length+1);
    CHECK(!t.w.initial && t.w.count>=4);
    for(unsigned j=0;j<3;j++){
        unsigned k=0;
        while(k<t.w.count && t.d[k].at<d[j].at)k++;
        CHECK(k<t.w.count && t.d[k].at==d[j].at && t.d[k].level==d[j].level);
        CHECK(t.d[k].width==d[j].width && t.d[k].born==g.now);
    }
    partition(p,1,0,g.start,PS_TURN-g.start);
    partition(p,1,0,0,146);
    partition(p,1,0,U/3,41*U);
    ps_domain tiny[1];ps_window w;
    CHECK(!ps_platter_scan(p,1,0,0,PS_TURN,tiny,1,&w));
    CHECK(!ps_platter_scan(p,1,0,0,PS_TURN+1,tiny,1,&w));
    CHECK(!ps_platter_scan(p,4,0,0,1,tiny,1,&w));
    CHECK(!ps_platter_scan(p,0,2,0,1,tiny,1,&w));
    g=gate(PS_TURN-U,U);
    CHECK(ps_platter_write(p,2,0,&g,d,1));
    CHECK(level(p,2,0,0)==24001 && level(p,2,0,1)==0);
    CHECK(!ps_platter_write(p,2,0,&g,d,2));
    ps_platter_close(p);
}

static void overwrite(void)
{
    ps_platter *p=ps_platter_open(NULL,6,2,1,0,NULL,NULL);
    CHECK(p);
    ps_gate g=gate(4*U+17,4*U);
    const uint64_t x=g.start;
    ps_domain old[]={{U/4,27000,87,0},{2*U,-28000,53,0},{3*U,25000,33,0}};
    ps_domain rev[]={{U/4,-29000,81,0},{2*U,19500,99,0},{3*U,-23000,12,0}};
    CHECK(ps_platter_write(p,1,1,&g,old,3));
    uint64_t revision=ps_platter_revision(p);
    trace initial=scan(p,1,1,x,g.length+1);
    CHECK(initial.w.passes==1);
    g.current_ma=4;
    CHECK(ps_platter_write(p,1,1,&g,rev,3));
    trace weak=scan(p,1,1,x,g.length+1);
    equal_trace(&weak,&initial);
    g.current_ma=35;g.powered=0;
    CHECK(ps_platter_write(p,1,1,&g,rev,3));
    weak=scan(p,1,1,x,g.length+1);
    equal_trace(&weak,&initial);
    CHECK(ps_platter_revision(p)==revision);
    g.powered=3*U/2;g.current_ma=11;
    CHECK(ps_platter_write(p,1,1,&g,rev,3));
    int partial=level(p,1,1,x+U);
    CHECK(partial>0 && partial<27000);
    g.current_ma=35;g.now++;
    CHECK(ps_platter_write(p,1,1,&g,rev,3));
    CHECK(level(p,1,1,x+U)==-29000);
    CHECK(level(p,1,1,x+g.powered+1)==27000);
    CHECK(level(p,1,1,x+2*U+1)==-28000);
    CHECK(level(p,1,1,x+3*U+1)==25000);
    trace tail=scan(p,1,1,x+2*U,U+1);
    CHECK(tail.w.count==2 && tail.d[0].born==g.now-1 && tail.d[1].born==g.now-1);
    CHECK(tail.d[0].width==53 && tail.d[1].width==33);
    ps_domain bad[]={{42,1,1,0},{41,2,1,0}};
    CHECK(!ps_platter_write(p,1,1,&g,bad,2));
    bad[1].at=42;
    CHECK(!ps_platter_write(p,1,1,&g,bad,2));
    g.powered=g.length+1;
    CHECK(!ps_platter_write(p,1,1,&g,rev,3));
    g.powered=g.length;g.rpm=NAN;
    CHECK(!ps_platter_write(p,1,1,&g,rev,3));
    partition(p,1,1,x,g.powered);
    CHECK(ps_platter_revision(p)==revision+2);
    ps_platter_close(p);
}

/* Preserve unpowered material under a succession of splices. Every
 * second pulse is beyond the power cut. Compare the entire untouched
 * open arc, allowing a new splice boundary exactly at gate-off. */
static void splices(void)
{
    ps_platter *p=ps_platter_open(NULL,2,1,1,0,NULL,NULL);
    CHECK(p);
    uint64_t phase=PS_TURN-1111111;
    for(unsigned i=0;i<32;i++){
        uint64_t length=(2+i%12)*U+33*i;
        ps_gate g=gate(phase,length);
        g.powered=length/2;
        ps_domain malformed[]={{length/4,17001,112,0},{3*length/4,-21787,132,0}};
        uint64_t end=phase+g.powered+1,span=PS_TURN-g.powered-1;
        trace before=scan(p,0,0,end,span);
        CHECK(ps_platter_write(p,0,0,&g,malformed,2));
        CHECK(level(p,0,0,phase+g.powered)==17001);
        /* Evict before measuring state to exercise angular tile joins. */
        CHECK(level(p,1,0,0)==0);
        trace after=scan(p,0,0,end,span);
        /* Per-tile pass counts are allowed to change when a tile straddles
         * the splice. Domain coordinates, remanence and history must not. */
        before.w.passes=after.w.passes=0;
        equal_trace(&before,&after);
        partition(p,0,0,phase,length/4);
        phase=(phase*UINT64_C(25214903917)+11)&PS_MASK;
    }
    ps_platter_close(p);
}

static void raw_pulses(void)
{
    ps_platter *p=ps_platter_open(NULL,1,1,1,0,NULL,NULL);
    CHECK(p);
    ps_gate g=gate(PS_TURN-3*U,2*U);
    /* No WRITE DATA toggles. A DC field that crosses coercivity before
     * the 2.5 tau settling event still reaches full strength. */
    CHECK(ps_platter_pulses(p,0,0,&g,NULL,0));
    CHECK(level(p,0,0,g.start+U)==-32767);
    CHECK(level(p,0,0,g.start+g.length+1)==0);
    /* Two very close transitions should fail to reverse the head.
     * Two separated pulses then change polarity with RL crossing delay. */
    const uint64_t ps[]={200000,201000,563000,1199900};
    CHECK(ps_platter_pulses(p,0,0,&g,ps,4));
    trace t=scan(p,0,0,g.start,g.length);
    unsigned positive=0;
    double units=PS_TURN*g.rpm/60e12;
    double rising=0,falling=0;
    for(unsigned i=0;i<t.w.count;i++){
        if(t.d[i].level>0){positive++;rising=t.d[i].at/units;}
        else if(positive)falling=t.d[i].at/units;
    }
    double lag=14000*log(70./24.);
    CHECK(positive==1 && fabs(rising-563000-lag)<1 && fabs(falling-1199900-lag)<1);
    const uint64_t broken[]={700000,600000};
    CHECK(!ps_platter_pulses(p,0,0,&g,broken,2));
    CHECK(!ps_platter_pulses(p,0,0,&g,NULL,1));
    trace again=scan(p,0,0,g.start,g.length);
    equal_trace(&t,&again);
    ps_platter_close(p);
}

static void radial(const char *file)
{
    ps_platter *p=ps_platter_open(file,7,3,1,0,NULL,NULL);
    CHECK(p);
    ps_gate g=gate(PS_TURN-U,2*U);
    const ps_domain d={U,30000,257,0};
    for(unsigned c=1;c<=4;c++)for(unsigned h=0;h<3;h++)
        CHECK(ps_platter_write(p,c,h,&g,&d,1));
    CHECK(level(p,2,0,1)==30000 && level(p,3,0,1)==30000);
    ps_domain opposite={U,-20000,321,0};
    g.offset=.55;
    CHECK(ps_platter_write(p,2,0,&g,&opposite,1));
    CHECK(level(p,2,0,1)<30000 && level(p,3,0,1)<30000);
    CHECK(level(p,1,0,1)==30000 && level(p,4,0,1)==30000);
    CHECK(level(p,2,1,1)==30000 && level(p,3,1,1)==30000);
    trace first=scan(p,2,0,0,PS_TURN),second=scan(p,3,0,0,PS_TURN);
    uint64_t revision=ps_platter_revision(p);
    CHECK(ps_platter_scar(p,1,2,1,2,PS_TURN-U/4,U/2,.75));
    for(unsigned c=1;c<=3;c++)for(unsigned h=1;h<=2;h++){
        const int expected=c==3?30000:7500;
        trace t=scan(p,c,h,0,1);
        CHECK(t.w.count==1 && t.d[0].level==expected);
        CHECK(level(p,c,h,1)==expected);
        partition(p,c,h,PS_TURN-U,U+1);
    }
    CHECK(!ps_platter_scar(p,1,2,0,3,U,U,.7));
    CHECK(ps_platter_revision(p)==revision+1);
    g.offset=0;
    CHECK(ps_platter_write(p,1,1,&g,&opposite,1));
    CHECK(level(p,1,1,1)==-5000);
    /* A deliberately irregular pulse train with no ID or check field,
     * then a short overlapping replacement that stops before its second
     * change. Reconstructed sectors could not express this recording. */
    g=gate(7*U+191,5*U);
    ps_domain odd[]={{73*U/100,19700,19,0},{U+13,-18300,84,0},
                     {U+14,28000,7,0},{2*U+15,-23000,191,0}};
    CHECK(ps_platter_write(p,6,2,&g,odd,4));
    g.powered=U;
    g.now++;
    ps_domain replacement[]={{U/2,14000,21,0},{3*U/2,-17890,42,0}};
    CHECK(ps_platter_write(p,6,2,&g,replacement,2));
    trace interrupted=scan(p,6,2,g.start,g.length);
    CHECK(level(p,6,2,g.start+U/2+1)==14000);
    CHECK(level(p,6,2,g.start+U+14)==-18300);
    CHECK(level(p,6,2,g.start+U+15)==28000);
    ps_platter_close(p);
    CHECK(!ps_platter_open(file,8,3,1,1,NULL,NULL));
    p=ps_platter_open(file,7,3,1,1,NULL,NULL);
    CHECK(p);
    CHECK(!ps_platter_write(p,2,0,&g,&opposite,1));
    CHECK(!ps_platter_scar(p,0,1,1,1,0,U,.4));
    CHECK(!ps_platter_pulses(p,0,0,&g,NULL,0));
    CHECK(ps_platter_revision(p)==1);
    CHECK(level(p,1,1,1)==-5000 && level(p,2,2,1)==7500);
    for(int k=0;k<4;k++){
        trace a=scan(p,2,0,0,PS_TURN),b=scan(p,3,0,0,PS_TURN);
        equal_trace(&a,&first);equal_trace(&b,&second);
        trace saved=scan(p,6,2,g.start,g.length);
        equal_trace(&saved,&interrupted);
    }
    ps_platter_close(p);
}

static void runout(void)
{
    ps_platter *p=ps_platter_open(NULL,4,1,1,0,NULL,NULL);
    CHECK(p);
    ps_gate g=gate(0,PS_TURN);
    g.runout=.5;
    ps_domain d[]={{PS_TURN/4,25000,25,0},{PS_TURN*3/4,-25000,25,0}};
    CHECK(ps_platter_write(p,1,0,&g,d,2));
    /* A sinusoidal tracking error peaks on opposite sides at 90 and 270 degrees. */
    CHECK(level(p,2,0,PS_TURN/4+1)>0 && level(p,0,0,PS_TURN/4+1)==0);
    CHECK(level(p,0,0,PS_TURN*3/4+1)<0 && level(p,2,0,PS_TURN*3/4+1)==0);
    CHECK(scan(p,3,0,0,PS_TURN).w.count==0);
    ps_platter_close(p);
}

static int fail_second(void *user,unsigned c,unsigned h,ps_domain *out,unsigned capacity)
{
    (void)h;
    if(!capacity || (c==1 && *(int *)user))return -1;
    *out=(ps_domain){U,17000,130,512};
    return 1;
}
static void rollback(void)
{
    int fail=1;
    ps_platter *p=ps_platter_open(NULL,2,1,1,0,fail_second,&fail);
    CHECK(p);
    ps_gate g=gate(0,3*U);g.offset=.5;
    ps_domain d={2*U,-30000,201,0};
    trace before=scan(p,0,0,0,PS_TURN);
    uint64_t revision=ps_platter_revision(p);
    CHECK(!ps_platter_write(p,0,0,&g,&d,1));
    fail=0;
    trace after=scan(p,0,0,0,PS_TURN);
    equal_trace(&before,&after);
    CHECK(ps_platter_revision(p)==revision);
    CHECK(ps_platter_write(p,0,0,&g,&d,1));
    CHECK(level(p,0,0,2*U+1)!=17000 && level(p,1,0,2*U+1)!=17000);
    CHECK(ps_platter_revision(p)==revision+1);
    ps_platter_close(p);
}

/* A raw write crosses the index with the head between two tracks.
 * The first band has already been evicted by the time the second
 * band is processed. Both must survive a cutoff and one commit. */
static void interrupted_neighbors(const char *file)
{
    ps_platter *p=ps_platter_open(file,7,3,1,0,NULL,NULL);
    CHECK(p && ps_platter_revision(p)==1);
    ps_gate g=gate(PS_TURN-2*U,6*U);
    ps_domain old[]={{U/2,12000,87,0},{3*U+13,-25000,95,0},{4*U+17,19500,155,0}};
    for(unsigned c=5;c<=6;c++) CHECK(ps_platter_write(p,c,0,&g,old,3));
    const uint64_t revision=ps_platter_revision(p);
    CHECK(revision==3);
    trace untouched=scan(p,4,0,0,PS_TURN);
    g=gate(PS_TURN-U,4*U);
    g.powered=2*U;
    g.offset=.55;
    g.now++;
    /* At 3,600 RPM the third pulse is beyond the power cut. */
    const uint64_t times[]={65000000,390000000,640000000};
    CHECK(ps_platter_pulses(p,5,0,&g,times,3));
    CHECK(ps_platter_revision(p)==revision+1);
    trace written[2];
    for(unsigned c=5;c<=6;c++){
        CHECK(level(p,c,0,0)>12000);
        CHECK(level(p,c,0,U-1)<12000);
        CHECK(level(p,c,0,U+1)==12000);
        CHECK(level(p,c,0,U+14)==-25000);
        CHECK(level(p,c,0,2*U+18)==19500);
        written[c-5]=scan(p,c,0,0,PS_TURN);
    }
    trace unaffected=scan(p,4,0,0,PS_TURN);
    equal_trace(&untouched,&unaffected);
    CHECK(ps_platter_revision(p)==revision+1);
    ps_platter_close(p);
    p=ps_platter_open(file,7,3,1,1,NULL,NULL);
    CHECK(p && ps_platter_revision(p)==1);
    for(unsigned i=0;i<8;i++){
        trace saved=scan(p,5+(i%2),0,0,PS_TURN);
        equal_trace(&written[i%2],&saved);
    }
    CHECK(ps_platter_revision(p)==1);
    ps_platter_close(p);
}

int main(void)
{
    CHECK(ps_platter_revision(NULL)==0);
    CHECK(!ps_platter_open(NULL,0,1,1,0,NULL,NULL));
    CHECK(!ps_platter_open(NULL,1,1,0,0,NULL,NULL));
    wrap();
    overwrite();
    splices();
    raw_pulses();
    runout();
    rollback();
    char name[128];
    snprintf(name,sizeof name,"angular-%llu-%lu.psflux",(unsigned long long)time(NULL),(unsigned long)clock());
    FILE *f=fopen(name,"wbx");CHECK(f);fclose(f);
    radial(name);
    interrupted_neighbors(name);
    /* A read-only SQLite connection cannot remove its empty WAL or SHM.
     * Let a last normal close checkpoint this scratch database. */
    ps_platter *finish=ps_platter_open(name,7,3,1,0,NULL,NULL);
    CHECK(finish);
    ps_platter_close(finish);
    CHECK(!remove(name));
    puts("Angular persistence, wrap, coercivity, pulse timing, interrupted gates, adjacent tracks, scars and rollback passed.");
    return 0;
}
