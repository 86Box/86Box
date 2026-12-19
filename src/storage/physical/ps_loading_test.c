/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) {fprintf(stderr,"loader check %d: %s\n",__LINE__,#x); exit(1);} } while(0)

static unsigned stroke(ps_drive *d,unsigned action,int closed,int media,FILE *audio)
{
    CHECK(ps_load_command(d,action));
    double us=ps_load_remaining_us(d);
    CHECK(us>0 && us<20000000);
    unsigned n=(unsigned)(us*.048+.5);
    float buf[240],peak=0;
    ps_load_state l;
    ps_state state;
    for (unsigned left=n;left;) {
        unsigned count=left>240 ? 240 : left>1 ? left-1 : 1;
        CHECK(ps_get_load(d,&l) && l.moving);
        CHECK(ps_get_state(d,&state));
        if (l.braking) CHECK(l.position==1);
        ps_render(d,buf,count);
        if (audio) fwrite(buf,sizeof(float),count,audio);
        for (unsigned i=0;i<count;i++) {
            CHECK(buf[i]>-1 && buf[i]<1);
            if (buf[i]>peak) peak=buf[i];
        }
        left-=count;
        if (left) {
            CHECK(ps_get_state(d,&state));
            CHECK(!state.read_gate && !state.write_gate);
        }
    }
    CHECK(ps_get_load(d,&l) && !l.moving && !l.stalled);
    CHECK(l.closed==(unsigned)closed && l.media==(unsigned)media);
    CHECK(peak>.00001f);
    printf("  action %u %.3f ms peak %.5f\n",action,us/1000,peak);
    return n;
}

static void pause_drive(ps_drive *d,FILE *audio)
{
    float buf[240];
    for(int i=0;i<100;i++) {
        ps_render(d,buf,240);
        if(audio) fwrite(buf,sizeof(float),240,audio);
    }
}

/* Same forces and clock. Subtract the attenuated direct path to isolate
 * cavity + room energy, including the tail. A unit-gain recirculating
 * room used to bury the device itself in all four tower renders. */
static void check_room(const ps_config *c)
{
    ps_drive *dry=ps_create(c), *wet=ps_create(c);
    CHECK(dry && wet && ps_set_case(dry,"tower") && ps_set_case(wet,"tower-room"));
    double direct=0, reflected=0;
    for(unsigned action=0;action<2;action++) {
        const unsigned command=action ? PS_INSERT : PS_EJECT;
        CHECK(ps_load_command(dry,command) && ps_load_command(wet,command));
        double duration=ps_load_remaining_us(dry);
        CHECK(duration>0 && duration==ps_load_remaining_us(wet));
        unsigned left=(unsigned)(duration*.048+.5)+24000;
        while(left) {
            float a[257],b[257];
            unsigned n=left>257 ? 257 : left;
            ps_render(dry,a,n);
            ps_render(wet,b,n);
            for(unsigned i=0;i<n;i++) {
                double residual=b[i]/.84-a[i];
                direct+=a[i]*a[i];
                reflected+=residual*residual;
            }
            left-=n;
        }
    }
    CHECK(reflected>direct*.05 && reflected<direct);
    ps_destroy(dry);
    ps_destroy(wet);
}

/* Compare a quarter millisecond of motion with the local energy
 * over the central half of the stroke. When the third gear order
 * dominated the sound this ratio was about 2 on both transports. */
static void check_travel(const float *out,unsigned frames)
{
    CHECK(frames>4800);
    double energy=0,change=0;
    for(unsigned i=frames/4;i<frames*3/4;i++) {
        const double dx=out[i]-out[i-12];
        energy+=out[i]*out[i];
        change+=dx*dx;
    }
    CHECK(energy>1e-5 && change>.65*energy && change<1.8*energy);
}

/* Check the real tower-room output at the tray stop, retainer and switch.
 * The old clamp excited a nearly periodic 872 Hz ring. First-difference
 * energy and the residual at one period detect that regression even if
 * the whole transport is scaled up or down. */
static void check_closing(const ps_config *c)
{
    ps_drive *d=ps_create(c);
    CHECK(d && ps_set_case(d,"tower-room") && ps_load_initial(d,0,0));
    CHECK(ps_load_command(d,PS_INSERT));
    unsigned n=(unsigned)(ps_load_remaining_us(d)*.048+.5);
    CHECK(n>4800 && n<10*48000);
    float *out=calloc(n+1920,sizeof *out);
    CHECK(out);
    unsigned stop=0,clamp=0;
    for(unsigned i=0;i<n;i+=24) {
        ps_load_state l;
        ps_render(d,out+i,n-i<24?n-i:24);
        CHECK(ps_get_load(d,&l));
        if(!stop && l.position==1) stop=i;
        if(!clamp && l.clamp>=.88) clamp=i;
    }
    ps_render(d,out+n,1920);
    CHECK(stop>48 && clamp>stop+1728 && n>clamp+1728);
    check_travel(out,stop);
    const unsigned starts[]={stop,clamp,n};
    for(unsigned j=0;j<3;j++) {
        const float *p=out+starts[j]-48;
        double energy=0,edge=0,residual=0,peak=0;
        unsigned peak_at=0;
        for(unsigned i=1;i<1728;i++) {
            double dx=p[i]-p[i-1];
            energy+=p[i]*p[i];
            edge+=dx*dx;
            if(p[i]*p[i]>peak) {
                peak=p[i]*p[i];
                peak_at=i;
            }
            /* The switch leaf is audible over a much shorter window
             * than the case reflections from the preceding impact. */
            if(j==2 && i==143) CHECK(edge>.020*energy);
            if(i>=55) {
                double r=p[i]-p[i-55];
                residual+=r*r;
            }
        }
        CHECK(energy>1e-5);
        if(j==0) CHECK(edge>.020*energy);
        if(j==1) {
            /* The loaded hub has a softer edge than the stop. In the
             * Gateway reference, 36 ms of clamp audio has a difference
             * energy ratio near .005. A switch-like spike was >.030. */
            CHECK(edge>.002*energy && edge<.014*energy);
            CHECK(residual>1.3*energy && 1728*peak<45*energy);
            CHECK(peak_at>48+96 && peak_at<48+384);
        }
    }
    free(out);
    CHECK(ps_load_command(d,PS_EJECT));
    const unsigned opening=(unsigned)(ps_load_remaining_us(d)*.048+.5);
    CHECK(opening>4800 && opening<10*48000);
    out=calloc(opening,sizeof *out);
    CHECK(out);
    ps_render(d,out,opening);
    check_travel(out,opening);
    free(out);
    ps_destroy(d);
}

static void check_optical_profiles(int dvd,unsigned fidelity)
{
    ps_config c;
    CHECK(ps_profile_config(&c,dvd?"dvd-quicktray":"cd-quicktray",48000));
    c.fidelity=fidelity;
    ps_drive *d=ps_create(&c);
    CHECK(d);
    unsigned open=stroke(d,PS_EJECT,0,0,NULL);
    unsigned close=stroke(d,PS_INSERT,1,1,NULL);
    CHECK(open>50000 && open<56000 && close>50000 && close<56000);
    ps_destroy(d);

    CHECK(ps_profile_config(&c,dvd?"dvd-slim":"cd-slim",48000));
    c.fidelity=fidelity;
    d=ps_create(&c);
    CHECK(d && ps_load_initial(d,1,1) && ps_optical_speed(d,1) && ps_access(d,0,PS_READ,1));
    /* Measure current ripple on a moving rotor, then after the
     * controller has handed off to normal speed regulation. */
    ps_state state;
    double hi=-1,lo=1;
    unsigned samples=0;
    float out;
    for(unsigned i=0;i<96000;i++) {
        ps_render(d,&out,1);
        CHECK(ps_get_state(d,&state) && out>-1 && out<1);
        if(state.rpm>35 && state.rpm<95) {
            if(state.current>hi) hi=state.current;
            if(state.current<lo) lo=state.current;
            samples++;
        }
        if(state.rpm>300) break;
    }
    CHECK(samples>500 && hi-lo>.15 && state.rpm>300);
    ps_render(d,NULL,48000*3);
    CHECK(ps_get_state(d,&state) && state.read_gate);
    ps_destroy(d);
}

int main(int argc,char **argv)
{
    const unsigned kinds[]={PS_FLOPPY_35,PS_FLOPPY_525,PS_CD,PS_DVD};
    for (unsigned i=0;i<4;i++) {
        ps_config c;
        CHECK(ps_defaults(&c,kinds[i],48000));
        c.fidelity=PS_DETAILED;
        ps_drive *d=ps_create(&c);
        CHECK(d && ps_set_case(d,"tower-room"));
        FILE *audio=argc==5 ? fopen(argv[i+1],"wb") : NULL;
        CHECK(argc==1 || audio);
        printf("mechanism %u\n",kinds[i]);
        pause_drive(d,audio);
        unsigned eject=stroke(d,PS_EJECT,0,0,audio);
        pause_drive(d,audio);
        unsigned insert=stroke(d,PS_INSERT,1,1,audio);
        pause_drive(d,audio);
        if(audio) fclose(audio);
        CHECK(eject>4800 && insert>4800);
        CHECK(ps_load_command(d,PS_EJECT));
        ps_render(d,NULL,2400);
        ps_drive *copy=ps_drive_clone(d);
        CHECK(copy && ps_load_remaining_us(copy)==ps_load_remaining_us(d));
        float a[480],b[480];
        ps_render(d,a,480); ps_render(copy,b,480);
        CHECK(!memcmp(a,b,sizeof a));
        ps_destroy(copy);
        CHECK(stroke(d,PS_INSERT,1,1,NULL)>insert);
        if (i>=2) {
            CHECK(ps_optical_speed(d,8));
            CHECK(ps_optical_toc(d,12)==(i==2));
            CHECK(ps_access(d,.5,PS_READ,1));
            ps_state state;
            ps_optical_state o;
            ps_render(d,NULL,14400);
            CHECK(ps_get_state(d,&state) && !state.rpm && !state.read_gate);
            CHECK(ps_access(d,.5,PS_READ,1));
            unsigned lead=0;
            for(unsigned k=0;k<700;k++) {
                ps_render(d,NULL,480);
                CHECK(ps_get_state(d,&state) && ps_get_optical(d,&o));
                if(o.speed_stage==1 && state.rpm>.99*c.nominal_rpm) {
                    CHECK(state.radius<=c.inner_mm+.005 && !state.read_gate);
                    lead++;
                }
                if(state.read_gate) break;
            }
            CHECK(state.read_gate && state.rpm>100 && lead>=(i==2?115:10));
            CHECK(stroke(d,PS_EJECT,0,0,NULL)>eject);
            stroke(d,PS_CLOSE_EMPTY,1,0,NULL);
            stroke(d,PS_EXCHANGE,1,1,NULL);
            ps_command blind={c.nominal_rpm,c.inner_mm,PS_READ,PS_FAULT_FOCUS};
            CHECK(ps_command_set(d,&blind));
            ps_render(d,NULL,48000);
            CHECK(ps_get_state(d,&state) && !state.rpm && !state.read_gate);
            CHECK(ps_get_optical(d,&o) && !o.focus_locked && o.focus_sweeps>1);
        } else if(!i) {
            CHECK(ps_load_command(d,PS_EJECT));
            ps_render(d,NULL,9600);
            ps_load_state path;
            CHECK(ps_get_load(d,&path) && path.moving && !path.velocity &&
                  path.position>.25 && path.position<.90 && !path.clamp);
        }
        ps_destroy(d);
        if(argc==1) {
            if(i>=2) check_closing(&c);
            if(i>=2) check_optical_profiles(i==3,PS_DETAILED);
            c.fidelity=PS_REALTIME;
            if(i>=2) check_closing(&c);
            if(i>=2) check_optical_profiles(i==3,PS_REALTIME);
            check_room(&c);
        }
    }
    return 0;
}
