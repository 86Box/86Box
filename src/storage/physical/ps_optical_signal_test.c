/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_optical_signal.h"
#include "ps_disc_field.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define CHECK(x) do { if(!(x)) {fprintf(stderr,"signal %d: %s\n",__LINE__,#x); exit(1);} } while(0)

static void test(unsigned kind,const char *path)
{
    const ps_86o_track track={1,1,4,0,16,2048,0};
    const int cd=kind==PS_CD;
    unsigned cells=cd?PS_86O_CD_BITS:PS_86O_DVD_BITS;
    ps_86o_defect loss={0,cells,0,0};
    uint8_t data[2048]={0};
    ps_86o *w=ps_86o_create(path,kind,&track,1);
    CHECK(w);
    for(unsigned i=0;i<16;i++) {
        data[i]=i+1;
        CHECK(ps_86o_append(w,data,sizeof data,i==2?&loss:NULL,i==2,NULL,0));
    }
    CHECK(ps_86o_finish(w));
    ps_86o *im=ps_86o_open(path);
    ps_optical_signal a,b,dark,lead,fast;
    CHECK(im && ps_86o_signal(im,0,1,&lead) && lead.leadin);
    CHECK(ps_86o_signal(im,0,0,&a) && ps_86o_signal(im,1,0,&b));
    CHECK(memcmp(a.bin,b.bin,sizeof a.bin));
    CHECK(ps_86o_signal(im,2,0,&dark));
    CHECK(ps_86o_signal_fast(im,2,&fast));
    CHECK(fast.bins==dark.bins && !memcmp(fast.bin,dark.bin,sizeof fast.bin));
    CHECK(ps_86o_signal_fast(im,0,&fast) && fast.bins==128);
    for(unsigned i=0;i<fast.bins;i++)
        CHECK(fast.bin[i].light==255 && fast.bin[i].edges>15 && fast.bin[i].edges<100);
    CHECK(!ps_86o_signal_fast(im,16,&fast));
    CHECK(!ps_86o_signal(im,16,0,&lead));
    for(unsigned i=0;i<a.bins;i++)
        CHECK(a.bin[i].light==255 && !dark.bin[i].light && !dark.bin[i].edges);
    ps_86o_close(im);
    CHECK(!remove(path));
    for(int detailed=0;detailed<=1;detailed++) {
        ps_config cfg;
        CHECK(ps_defaults(&cfg,kind,48000));
        cfg.fidelity=detailed;
        ps_drive *d=ps_create(&cfg);
        CHECK(d && ps_set_case(d,"tower-room") && ps_load_initial(d,1,1));
        CHECK(ps_optical_speed(d,1) && ps_access(d,0,PS_READ,1));
        ps_state st;
        float y[240];
        /* Two different lead-in patterns can already affect the coils
         * before the clock qualifies. Neither may finish a data read. */
        CHECK(ps_86o_signal_fast(NULL,0,&fast)==0);
        ps_drive *reference=ps_drive_clone(d);
        CHECK(reference && ps_optical_observe(d,&lead));
        int observed=0;
        for(unsigned j=0;j<800;j++) {
            ps_render(d,y,120);
            ps_render(reference,NULL,120);
            CHECK(ps_get_state(d,&st));
            if(st.rpm>.95*cfg.nominal_rpm) break;
            ps_optical_state o,r;
            CHECK(ps_get_optical(d,&o) && ps_get_optical(reference,&r));
            CHECK(!st.read_gate && ps_optical_pending(d));
            if(fabs(o.focus_a-r.focus_a)>1e-8 && fabs(o.tracking_a-r.tracking_a)>1e-8)
                observed=1;
        }
        CHECK(observed);
        ps_destroy(reference);
        for(unsigned i=0;i<2000;i++) {
            ps_render(d,y,240);
            CHECK(ps_get_state(d,&st));
            if(st.read_gate) break;
        }
        CHECK(st.read_gate);
        ps_drive *other=ps_drive_clone(d);
        CHECK(other && ps_optical_observe(d,&a) && ps_optical_observe(other,&b));
        double df=0,dt=0,da=0;
        unsigned n=0;
        while(ps_optical_pending(d) && n++<900) {
            float x,z;
            ps_optical_state o,p;
            ps_render(d,&x,1); ps_render(other,&z,1);
            CHECK(ps_get_optical(d,&o) && ps_get_optical(other,&p));
            df+=fabs(o.focus_a-p.focus_a);
            dt+=fabs(o.tracking_a-p.tracking_a);
            da+=fabs(x-z);
        }
        CHECK(n>=(cd?600u:65u) && n<(cd?680u:80u));
        CHECK(df>1e-6 && dt>1e-6 && da>1e-7);
        ps_destroy(other);
        CHECK(ps_optical_observe(d,&dark));
        ps_optical_state o;
        ps_render(d,y,3);
        CHECK(ps_get_optical(d,&o) && o.focus_locked && !o.reflected);
        CHECK(ps_get_state(d,&st) && !st.read_gate);
        ps_render(d,y,18);
        CHECK(ps_get_optical(d,&o) && !o.focus_locked && !o.tracking_locked && o.recoveries);
        for(unsigned i=0;i<200;i++) {
            ps_render(d,y,240);
            CHECK(ps_get_state(d,&st));
            if(st.read_gate) break;
        }
        CHECK(!ps_optical_pending(d) && st.read_gate);
        /* Starting a coarse seek should break lock without snapping
         * the objective to centre. Check winding slew at 48 kHz on
         * both flanks and require the read gate to reopen each time. */
        for(unsigned direction=0;direction<2;direction++) {
            CHECK(ps_get_optical(d,&o));
            CHECK(ps_access(d,direction ? 0 : .65,PS_READ,1));
            for(unsigned j=0;j<288;j++) {
                double current=o.tracking_a;
                ps_render(d,y,1);
                CHECK(ps_get_optical(d,&o));
                CHECK(fabs(o.tracking_a-current)<.012);
                CHECK(ps_get_state(d,&st) && !st.read_gate);
            }
            for(unsigned j=0;j<1200;j++) {
                ps_render(d,y,240);
                CHECK(ps_get_state(d,&st));
                if(st.read_gate) break;
            }
            CHECK(st.read_gate);
        }
        CHECK(ps_optical_observe(d,&a) && ps_load_command(d,PS_EJECT) && !ps_optical_pending(d));
        ps_destroy(d);
    }
}
static void check_field(void)
{
    unsigned crossings[3]={0};
    for(unsigned k=0;k<3;k++) {
        double r=k==2 ? 48 : 24;
        unsigned turns=k==1 ? 32 : 16;
        double last=0;
        for(unsigned i=0;i<48000;i++) {
            double phase=(i*turns%48000)/48000.;
            ps_relief x=disc_relief(7,r,phase,turns/48000.,1.6);
            if(i && x.height*last<0) crossings[k]++;
            last=x.height;
        }
        ps_relief a=disc_relief(7,r,0,0,1.6),b=disc_relief(7,r,1,0,1.6);
        CHECK(a.height==b.height && a.wander==b.wander);
        b=disc_relief(7,r-1e-7,1-1e-8,0,1.6);
        CHECK(fabs(a.height-b.height)<1e-5 && fabs(a.wander-b.wander)<1e-5);
    }
    CHECK(crossings[0]>100 && abs((int)crossings[1]-2*(int)crossings[0])<35);
    CHECK(crossings[2]>1.45*crossings[0] && crossings[2]<2.6*crossings[0]);
}
int main(void)
{
    check_field();
    test(PS_CD,"test-receiver-cd.86o");
    test(PS_DVD,"test-receiver-dvd.86o");
    return 0;
}
