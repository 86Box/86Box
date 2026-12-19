/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_flux.h"
#include "ps_codec.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <time.h>

#define CHECK(expr) do{if(!(expr)){fprintf(stderr,"%d: %s\n",__LINE__,#expr);return 1;}}while(0)
enum { N=PS_CODEC_MAX_CELLS };
static uint8_t bytes[512],cells[N],decoded[N],out[512];
static ps_flux_transition track[N],copy[N];
static ps_flux_stats w,r;
static int test(unsigned profile,unsigned mode,int verbose)
{
    ps_flux_config c;
    ps_flux_defaults(&c);
    c.fidelity=mode;
    c.radius_mm=profile==0?57:profile==3?20:profile==4?19:30.48;
    c.precomp_ns=profile==1?12:0;
    unsigned codec=profile<3?PS_CODEC_MFM:PS_CODEC_RLL27;
    if(profile>=3){
        c.clock_hz=15e6;c.minimum_gap=3;
        if(profile==3)c.pw50_um=1.35;
        if(profile==4){
            c.clock_hz=30e6;c.nominal_rpm=3211;c.pw50_um=.53;c.rise_ns=6;
        }
    }
    clock_t start=clock();
    double worst=1e9,shift=0;
    int bad=0,errors=0;
    unsigned count=0;
    for(uint32_t seed=0;seed<64;seed++){
        uint32_t v=seed;
        for(unsigned j=0;j<sizeof bytes;j++){
            v=v*1664525u+1013904223u;
            bytes[j]=seed<3 ? (uint8_t[]){0,255,170}[seed] : (uint8_t)(v>>24);
        }
        count=ps_codec_encode(codec,seed,bytes,cells,N);
        CHECK(count);
        c.seed=seed;
        c.wear=.16;
        /* Opposed write/read offsets exercise acquisition immediately
         * inside the drive's READY window, including a long RLL gap. */
        double delta=(seed<32?.004:.0179)*((int)(seed%3)-1);
        c.rpm=c.nominal_rpm*(1+delta);
        CHECK(ps_flux_write(&c,cells,count,track,N,&w));
        CHECK(w.transitions>0&&!w.lost);
        c.rpm=c.nominal_rpm*(1-delta);
        CHECK(ps_flux_read(&c,track,w.transitions,decoded,count,&r));
        if(r.margin_mv<worst)worst=r.margin_mv;
        if(r.max_shift_ns>shift)shift=r.max_shift_ns;
        if(!ps_codec_decode(codec,seed,decoded,count,out)||memcmp(bytes,out,sizeof out)||memcmp(cells,decoded,count)){
            bad++;
            for(unsigned i=0;i<count;i++)if(cells[i]!=decoded[i])errors++;
        }
    }
    double us=(clock()-start)*1e6/(CLOCKS_PER_SEC*64.);
    if(verbose)printf("mode %u profile %u: bad %d errors %d, margin %.4f, residual %.2f ns, %.1f us per sector, %.2fx\n",
                       mode,profile,bad,errors,worst,shift,us,1e6*count/(c.clock_hz*us));
    return bad>0;
}

int main(int argc,char **argv)
{
    int failures=0;
    (void)argv;
    for(unsigned mode=0;mode<2;mode++)for(unsigned i=0;i<6;i++)failures+=test(i,mode,argc>1);
    CHECK(!failures);
    ps_flux_config c;
    ps_flux_defaults(&c);
    CHECK(sizeof(ps_flux_transition)==8);
    const unsigned n=ps_codec_encode(PS_CODEC_MFM,20,bytes,cells,N);
    CHECK(n && ps_flux_write(&c,cells,n,track,N,&w));
    const unsigned edges=w.transitions;
    CHECK(w.rms_ma>0 && w.rms_ma<w.peak_ma && w.peak_ma==35 && edges>1000);
    CHECK(!ps_flux_write(&c,cells,n,copy,edges-1,&w));
    CHECK(ps_flux_write(&c,cells,n,copy,N,&w));
    CHECK(edges==w.transitions && !memcmp(copy,track,edges*sizeof *track));
    CHECK(ps_flux_read(&c,track,edges,decoded,n,&r));
    CHECK(r.detected==edges && r.margin_mv>0 && !memcmp(cells,decoded,n));
    c.defect_center=ps_codec_data_offset(PS_CODEC_MFM)+200;
    c.defect_depth=1;c.defect_width=100;
    CHECK(ps_flux_read(&c,track,edges,decoded,n,&r));
    CHECK(r.rejected>0 && !ps_codec_decode(PS_CODEC_MFM,20,decoded,n,out));
    c.defect_depth=0;c.offtrack=1;
    CHECK(ps_flux_read(&c,track,edges,decoded,n,&r)&&!r.detected);
    c.offtrack=0;c.rpm=0;
    CHECK(ps_flux_read(&c,track,edges,decoded,n,&r)&&!r.detected);
    c.rpm=c.nominal_rpm;
    copy[2].position_q16=copy[1].position_q16;
    CHECK(!ps_flux_read(&c,copy,edges,decoded,n,&r));
    /* A wider spacing between field reversals lets a slow coil reach
     * threshold. Rewriting with low current cannot switch a single grain. */
    const uint8_t test[]={1,0,1,0,1,0,0,0,0,0,0,0,0,0};
    c.rise_ns=300;
    CHECK(ps_flux_write(&c,test,sizeof test,copy,N,&w));
    CHECK(w.lost>0 && w.transitions>0);
    c.rise_ns=14;c.write_ma=4;
    CHECK(ps_flux_write(&c,test,sizeof test,copy,N,&w)&&!w.transitions&&w.lost==3);
    c.write_ma=35;c.noise=0;
    CHECK(ps_flux_write(&c,test,sizeof test,copy,N,&w)&&w.transitions==3);
    float ma[2],mv[2];
    CHECK(ps_flux_current(&c,test,sizeof test,.5,.14,ma,2));
    CHECK(ma[0]==-35 && fabs(ma[1]-35*(1-2/exp(1)))<1e-4);
    CHECK(ps_flux_wave(&c,copy,3,copy[0].position_q16/65536.,2,mv,2));
    CHECK(mv[0]>0 && mv[1]<0);
    /* A slower spindle crowds domains into a shorter angular span. */
    c.rpm*=.8;
    CHECK(ps_flux_write(&c,test,sizeof test,track,N,&w));
    CHECK(track[2].position_q16<copy[2].position_q16);
    c.rpm=NAN;
    CHECK(!ps_flux_read(&c,track,w.transitions,decoded,n,&r));
    return 0;
}
