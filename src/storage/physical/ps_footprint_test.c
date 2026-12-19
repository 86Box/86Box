/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_footprint.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do{if(!(expr)){fprintf(stderr,"%d: %s\n",__LINE__,#expr);return 1;}}while(0)

static int test(const char *name,double nominal_ma,unsigned fidelity)
{
    ps_config c;
    CHECK(ps_profile_config(&c,name,48000));
    c.fidelity=fidelity;
    ps_medium *m=ps_media_create(&c,PS_MFM,4,17,4);
    CHECK(m);
    ps_state s={0};
    s.rpm=c.nominal_rpm;s.bus_voltage=c.voltage;
    s.radius=c.outer_mm;s.radial_error=.031*c.track_pitch_mm;s.winding_c=24;
    ps_pass p,a,b;
    CHECK(ps_media_pass(m,&p,&s,0));
    memcpy(&a,&p,sizeof a);
    ps_footprint_apply(&c,&s,.125,&a);
    CHECK(!memcmp(&a,&p,sizeof p));
    s.locked=1;s.seek_busy=1;
    ps_footprint_apply(&c,&s,.125,&a);
    CHECK(!memcmp(&a,&p,sizeof p));
    s.seek_busy=0;
    ps_config other=c;
    other.kind=PS_HDD;
    ps_footprint_apply(&other,&s,.125,&a);
    CHECK(!memcmp(&a,&p,sizeof p));
    ps_footprint_apply(&c,&s,.125,&a);
    b=p;
    ps_footprint_apply(&c,&s,1000000000.125,&b);
    CHECK(a.offtrack==b.offtrack&&a.spacing_um==b.spacing_um);
    CHECK(fabs(a.write_ma-nominal_ma)<1e-10);
    b=p;
    ps_footprint_apply(&c,&s,.625,&b);
    CHECK(fabs((a.offtrack+b.offtrack)*.5-.031)<1e-12);
    CHECK(fabs(a.offtrack-b.offtrack)>1e-6);
    s.vibration=.2;
    b=p;
    ps_footprint_apply(&c,&s,.125,&b);
    CHECK(a.offtrack==b.offtrack&&b.spacing_um>a.spacing_um);
    s.vibration=0;
    b=p;b.rpm*=1.01;
    ps_footprint_apply(&c,&s,.125,&b);
    CHECK(b.spacing_um>a.spacing_um);

    /* A half-compliant rail at ambient should still give half current.
     * Heating affects the compliance knee, not the regulated plateau. */
    s.bus_voltage=.425*c.voltage;
    CHECK(ps_media_pass(m,&p,&s,0));
    b=p;
    ps_footprint_apply(&c,&s,.125,&b);
    CHECK(fabs(b.write_ma-.5*nominal_ma)<1e-10);
    s.winding_c=80;
    b=p;
    ps_footprint_apply(&c,&s,.125,&b);
    CHECK(b.offtrack>a.offtrack);
    CHECK(b.write_ma>.45*nominal_ma&&b.write_ma<.5*nominal_ma);
    s.bus_voltage=c.voltage;

    /* Fresh media, both radial extremes and a range of angular positions.
     * Use real projection, write channel, read channel and controller. */
    uint8_t bytes[512],readback[512];
    for(unsigned i=0;i<16;i++){
        for(unsigned j=0;j<sizeof bytes;j++)bytes[j]=(uint8_t)(i*127+j*61);
        s.radius=i%2?c.inner_mm:c.outer_mm;
        s.rpm=c.nominal_rpm*1.003;
        s.vibration=.15;
        CHECK(ps_media_pass(m,&p,&s,i%2));
        ps_footprint_apply(&c,&s,i/16.,&p);
        CHECK(fabs(p.write_ma-nominal_ma)<1e-10);
        CHECK(fabs(p.offtrack)<.1&&p.spacing_um>0&&p.spacing_um<.0762);
        const unsigned cylinder=(unsigned)lround((c.outer_mm-s.radius)/c.track_pitch_mm);
        const unsigned lba=cylinder*4*17+i;
        CHECK(ps_media_write(m,lba,bytes,&p)==PS_SECTOR_OK);
        s.rpm=c.nominal_rpm*.997;
        CHECK(ps_media_pass(m,&p,&s,i%2));
        ps_footprint_apply(&c,&s,i/16.,&p);
        CHECK(ps_media_read(m,lba,NULL,readback,&p)==PS_SECTOR_OK);
        CHECK(!memcmp(bytes,readback,sizeof bytes));
    }
    ps_media_destroy(m);
    return 0;
}

int main(void)
{
    for(unsigned mode=0;mode<2;mode++){
        CHECK(!test("seagate-st506",25,mode));
        CHECK(!test("seagate-st506-early",25,mode));
        CHECK(!test("seagate-st225",35,mode));
        CHECK(!test("seagate-st412",35,mode));
        CHECK(!test("seagate-st251",35,mode));
    }
    puts("ST-506 family footprint, thermal compliance and read/write passes OK.");
    return 0;
}
