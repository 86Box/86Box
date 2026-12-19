/* SPDX-License-Identifier: GPL-2.0-or-later
 * No ROM is required. An optional first argument names the directory
 * containing the four optional drive firmware files and enables the longer firmware regression.
 */
#include "physical_storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"clock test line %d: %s\n",__LINE__,#x); exit(1); } } while(0)

static ps_drive *make_drive(const char *profile,unsigned rate,unsigned detail,const char *roms)
{
    ps_config c;
    CHECK(ps_profile_config(&c,profile,rate));
    c.fidelity=detail;
    ps_drive *d=ps_create(&c);
    CHECK(d);
    if (roms) {
        char file[1024];
        uint8_t bytes[8192];
        CHECK(ps_mfm_rom_name(d));
        int size=snprintf(file,sizeof file,"%s/%s",roms,ps_mfm_rom_name(d));
        CHECK(size>0 && (size_t)size<sizeof file);
        FILE *f=fopen(file,"rb");
        CHECK(f);
        size_t n=fread(bytes,1,sizeof bytes,f);
        fclose(f);
        CHECK(ps_mfm_load(d,bytes,(uint32_t)n));
    }
    ps_mfm_state m;
    CHECK(ps_get_mfm(d,&m) && ps_mfm_rest(d,m.cylinders-1));
    CHECK(ps_access(d,0,PS_IDLE,1));
    return d;
}

static void rewind_test(ps_drive *d)
{
    float a[1017],b[1017];
    ps_state s={0},t={0};
    ps_mfm_state u={0},v={0};
    ps_drive *snapshot=ps_drive_clone(d);
    CHECK(snapshot);
    const uint64_t time=ps_time_ns(d);
    ps_render(d,a,1017);
    CHECK(ps_get_state(d,&s)&&ps_get_mfm(d,&u));
    CHECK(ps_advance_ns(d,223));
    ps_reset(d);
    CHECK(!ps_time_ns(d));
    CHECK(ps_drive_restore(d,snapshot));
    ps_destroy(snapshot);
    CHECK(time==ps_time_ns(d));
    ps_render(d,b,1);
    ps_render(d,b+1,231);
    ps_render(d,b+232,785);
    CHECK(ps_get_state(d,&t)&&ps_get_mfm(d,&v));
    CHECK(!memcmp(a,b,sizeof a)&&!memcmp(&s,&t,sizeof s)&&!memcmp(&u,&v,sizeof u));
    double en=0;
    for (unsigned i=0;i<1017;i++) en+=a[i]*a[i];
    /* A firmware-controlled motor can still be disabled during POST. */
    CHECK(isfinite(en) && (s.rpm<10 || en>0));
}

static void timeline(const char *profile,const char *roms,unsigned detail,unsigned blocks)
{
    const unsigned rate[]={48000,44100,96000};
    ps_drive *d[3];
    for (unsigned i=0;i<3;i++) d[i]=make_drive(profile,rate[i],detail,roms);
    unsigned ready=0;
    ps_mfm_state ref={0};
    ps_state s={0};
    for (unsigned j=1;j<=blocks;j++) {
        for (unsigned i=0;i<3;i++) {
            ps_state t={0};
            ps_mfm_state u={0};
            uint32_t n=rate[i]/100;
            if (ready && j==ready+1) CHECK(ps_access(d[i],.67,PS_READ,1));
            if (j%7==0) {
                CHECK(ps_advance_ns(d[i],411723));
                CHECK(ps_advance_ns(d[i],10000000-411723));
            } else if (i==1) {
                ps_render(d[i],NULL,73);
                ps_render(d[i],NULL,n-73);
            } else ps_render_load(d[i],NULL,NULL,n);
            CHECK(ps_time_ns(d[i])==j*UINT64_C(10000000));
            CHECK(ps_get_state(d[i],&t)&&ps_get_mfm(d[i],&u));
            CHECK(t.frame==(uint64_t)n*j);
            t.frame=0; /* The public frame counter follows the output clock. */
            if (i==0) { s=t; ref=u; }
            else {
                CHECK(!memcmp(&s,&t,sizeof s));
                CHECK(!memcmp(&ref,&u,sizeof ref));
                CHECK(ps_hdd_lines(d[i])==ps_hdd_lines(d[0]));
            }
        }
        if (!ready&&ref.ready&&ref.seek_complete) ready=j;
    }
    if (roms) {
        CHECK(ref.source==PS_MFM_ROM && ref.cycles);
        if (!strcmp(profile,"seagate-st225"))
            CHECK(ready && ref.host_steps && ref.ready && ref.seek_complete);
    }
    printf("%s %s %.2fs %.1f RPM, first ready (0 if pending) %ums, cycles %llu, host steps %u\n",
           profile,detail?"detailed":"fast",blocks*.01,s.rpm,10*ready,
           (unsigned long long)ref.cycles,ref.host_steps);
    CHECK(!ps_drive_restore(d[0],d[1]));
    for (unsigned i=0;i<3;i++) {
        CHECK(ps_advance_ns(d[i],33333));
        rewind_test(d[i]);
        ps_destroy(d[i]);
    }
}

int main(int argc,char **argv)
{
    timeline("seagate-st225",NULL,0,230);
    timeline("seagate-st506",NULL,1,65);
    const unsigned rates[]={22050,44100,48000,96000,192000};
    for (unsigned i=0;i<5;i++) {
        ps_drive *d=make_drive("seagate-st225",rates[i],0,NULL);
        CHECK(ps_set_case(d,"pb300sx-coupled"));
        CHECK(ps_advance_ns(d,222222223));
        ps_render(d,NULL,137);
        CHECK(ps_time_ns(d)==222222223+137*UINT64_C(1000000000)/rates[i]);
        rewind_test(d);
        ps_destroy(d);
    }
    if (argc>1) {
        timeline("seagate-st225",argv[1],0,1920);
        timeline("seagate-st412",argv[1],0,60);
        timeline("seagate-st251",argv[1],0,60);
        timeline("miniscribe-4020",argv[1],0,60);
    }
    return 0;
}
