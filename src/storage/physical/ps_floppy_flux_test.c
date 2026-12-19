/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_floppy_flux.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(x) do { if(!(x)) {fprintf(stderr,"floppy flux check %d: %s\n",__LINE__,#x); exit(1);} } while(0)

static void mechanism(unsigned kind, unsigned detail)
{
    ps_config c;
    CHECK(ps_defaults(&c,kind,48000));
    c.fidelity=detail ? PS_DETAILED : PS_REALTIME;
    ps_drive *d=ps_create(&c);
    ps_floppy_flux chan;
    CHECK(d && !ps_floppy_flux_update(&chan,d,detail));
    ps_command cmd={kind==PS_FLOPPY_525 ? 360 : 300,c.outer_mm,PS_READ,0};
    CHECK(ps_command_set(d,&cmd));
    ps_render(d,NULL,48);
    CHECK(ps_floppy_flux_update(&chan,d,detail));
    CHECK(ps_floppy_flux_period(&chan,1600,0,0)>3000);
    CHECK(!ps_floppy_flux_read(&chan,0,0,0,1,0,0,2));
    ps_render(d,NULL,48000);
    CHECK(ps_floppy_flux_update(&chan,d,detail));
    CHECK(chan.period_scale>.98 && chan.period_scale<1.02);
    /* All legal two-, three- and four-cell reversals must survive
     * recovered-phase extremes on a healthy settled track. */
    for(unsigned gap=2;gap<=4;gap++)
        for(int phase=-7;phase<=7;phase++) {
            CHECK(ps_floppy_flux_read(&chan,0,0,0,1,0,phase,gap));
            CHECK(!ps_floppy_flux_read(&chan,0,0,0,0,0,phase,gap));
        }
    cmd.faults=PS_FAULT_TRACKING;
    CHECK(ps_command_set(d,&cmd));
    ps_render(d,NULL,200);
    CHECK(ps_floppy_flux_update(&chan,d,detail));
    CHECK(!ps_floppy_flux_read(&chan,0,0,0,1,0,0,3));
    ps_destroy(d);
}

int main(void)
{
    for(unsigned i=0;i<2;i++) {
        mechanism(PS_FLOPPY_35,i);
        mechanism(PS_FLOPPY_525,i);
    }
    ps_floppy_flux f={1,1,.36,782,1};
    const int p[]={0,7,-7,4,0,-1,0};
    uint64_t ticks=0;
    for(unsigned i=1;i<sizeof(p)/sizeof(p[0]);i++)
        ticks+=ps_floppy_flux_period(&f,1600,p[i-1],p[i]);
    CHECK(ticks==9600);
    CHECK(ps_floppy_flux_period(&f,1600,0,4)==2000);
    CHECK(ps_floppy_flux_period(&f,1600,4,0)==1200);
    CHECK(ps_floppy_flux_period(&f,0,0,0)==0);
    CHECK(ps_floppy_flux_period(&f,UINT64_MAX,-7,7)==UINT64_MAX);
    /* A sparse hole and weak data both produce repeatable noise by
     * address on a pass, with a different realization after index. */
    for(unsigned data=0;data<=1;data++) {
        unsigned changed=0,ones=0;
        for(unsigned j=0;j<4096;j++) {
            unsigned bit=ps_floppy_flux_read(&f,3,j,11,data,1,0,0);
            CHECK(bit==ps_floppy_flux_read(&f,3,j,11,data,1,0,0));
            ones+=bit;
            changed+=bit!=ps_floppy_flux_read(&f,3,j,12,data,1,0,0);
        }
        CHECK(ones>1800 && ones<2300 && changed>1800 && changed<2300);
    }
    puts("Floppy flux channel OK");
    return 0;
}
