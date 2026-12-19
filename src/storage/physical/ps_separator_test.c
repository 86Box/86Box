/* SPDX-License-Identifier: GPL-2.0-or-later
 * Synthetic READ DATA and an actual written flux track. No codec,
 * sector size, guest filesystem or host audio device is required.
 */
#include "ps_flux.h"
#include "ps_separator.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do{if(!(expr)){fprintf(stderr,"%d: %s\n",__LINE__,#expr);return 1;}}while(0)
enum { N=4096 };
typedef struct {
    uint64_t time[N];
    double mv[N];
    unsigned n;
} Trace;
static Trace trace,again;
static ps_flux_transition track[N];
static uint8_t input[N],decoded[N];

static int collect(void *user,uint64_t time_ps,double signed_mv)
{
    Trace *t=user;
    if(t->n==N || (t->n && time_ps<=t->time[t->n-1]) || !isfinite(signed_mv))return 0;
    t->time[t->n]=time_ps;
    t->mv[t->n++]=signed_mv;
    return 1;
}

/* Replay the same absolute pulse times at host sample boundaries. A VCO
 * running at the sample rate would lose many edges even at 192 kHz. */
static int replay(ps_flux_config *c,unsigned host_hz)
{
    ps_separator s;
    CHECK(ps_separator_init(&s,c->separator,c->separator_hz,0,c->rise_ns,0));
    memset(decoded,0,N);
    unsigned i=0;
    for(uint64_t j=1;i<trace.n;j++){
        uint64_t boundary=j*UINT64_C(1000000000000)/host_hz;
        while(i<trace.n&&trace.time[i]<boundary){
            int64_t cell;
            CHECK(ps_separator_accept(&s,trace.time[i++],&cell));
            CHECK(cell>=0&&cell<N&&!decoded[cell]);
            decoded[cell]=1;
        }
    }
    CHECK(!memcmp(input,decoded,N));
    return 0;
}

static int track_test(unsigned profile,unsigned fidelity)
{
    ps_flux_stats st;
    ps_flux_config c;
    ps_flux_defaults(&c);
    c.fidelity=fidelity;
    c.precomp_ns=12;
    c.separator=profile;
    CHECK(ps_flux_write(&c,input,N,track,N,&st));
    unsigned n=st.transitions;
    CHECK(n>1000&&!st.lost);
    trace.n=again.n=0;
    CHECK(ps_flux_detect(&c,track,n,0,collect,&trace,&st));
    CHECK(n==trace.n&&n==st.detected&&!st.rejected);
    for(unsigned i=1;i<n;i++)CHECK(trace.mv[i]*trace.mv[i-1]<0);
    c.separator_hz=c.clock_hz*1.001;
    CHECK(ps_flux_detect(&c,track,n,0,collect,&again,&st));
    CHECK(again.n==n&&!memcmp(again.time,trace.time,n*sizeof *trace.time));
    CHECK(!memcmp(again.mv,trace.mv,n*sizeof *trace.mv));
    CHECK(ps_flux_read(&c,track,n,decoded,N,&st));
    CHECK(!memcmp(input,decoded,N));
    unsigned rates[]={8000,22050,44100,48000,96000,192000};
    for(unsigned i=0;i<sizeof rates/sizeof *rates;i++)CHECK(!replay(&c,rates[i]));

    /* Test two retries with unchanged transitions and noise field. */
    c.offtrack=.76;c.noise=.001;
    CHECK(ps_flux_read(&c,track,n,decoded,N,&st)&&st.rejected&&st.margin_mv<0);
    double weak_rms=st.rms_mv;
    for(unsigned retry=1;retry<=2;retry++){
        CHECK(ps_flux_read_retry(&c,track,n,decoded,N,&st,retry));
        CHECK(st.gain>1&&st.threshold_mv<.215&&st.rms_mv==weak_rms);
        CHECK(!st.rejected&&!memcmp(input,decoded,N));
    }
    c.offtrack=.83;
    CHECK(ps_flux_read_retry(&c,track,n,decoded,N,&st,1)&&st.rejected);
    CHECK(ps_flux_read_retry(&c,track,n,decoded,N,&st,2)&&!memcmp(input,decoded,N));
    c.defect_center=200;c.defect_width=100;c.defect_depth=1;
    CHECK(ps_flux_read_retry(&c,track,n,decoded,N,&st,2));
    CHECK(st.detected&&st.rejected&&memcmp(input,decoded,N));
    c.offtrack=1;
    CHECK(ps_flux_read_retry(&c,track,n,decoded,N,&st,2)&&!st.detected);
    CHECK(!ps_flux_read_retry(&c,track,n,decoded,N,&st,3));
    c.separator_hz=NAN;
    CHECK(!ps_flux_read(&c,track,n,decoded,N,&st));
    return 0;
}

static int clock_test(unsigned profile)
{
    ps_separator s,saved;
    int64_t cell,copy;
    /* Origin above 2^53 ps. Absolute time differences must retain each
     * picosecond. Actual channel runs at 30 MHz and the reference is
     * 1300 ppm high. Cells 0,3,6,... arrive 100000 ps apart. */
    uint64_t t=UINT64_C(17000000000000000000);
    CHECK(ps_separator_init(&s,profile,30e6*1.0013,t,0,0));
    t+=16667;
    for(int i=0;i<1000000;i++,t+=100000){
        if(i==500000)saved=s;
        CHECK(ps_separator_accept(&s,t,&cell)&&cell==3*i);
        if(i>=500000){
            CHECK(ps_separator_accept(&saved,t,&copy)&&cell==copy);
            CHECK(s.rate==saved.rate&&s.phase==saved.phase);
        }
    }
    CHECK(fabs(s.rate-1/1.0013)<1e-12&&s.max_error<.1);
    CHECK(!ps_separator_accept(&s,s.previous_ps,&cell));
    CHECK(!ps_separator_accept(&s,s.previous_ps-1,&cell));
    CHECK(ps_separator_accept(&s,t+UINT64_C(1000000000000000),&cell));
    CHECK(cell==INT64_C(30003000000));
    return 0;
}

int main(void)
{
    uint8_t pair[]={1,0,1,0,0,1};
    CHECK(fabs(ps_separator_arrival(pair,6,0,2,.12)-.62)<1e-12);
    CHECK(fabs(ps_separator_arrival(pair,6,2,2,.12)-2.38)<1e-12);
    CHECK(ps_separator_arrival(pair,6,5,2,.12)==5.5);
    CHECK(ps_separator_arrival(pair,6,6,2,.12)==6);
    for(unsigned i=0;i<N;i+=i<128?2:2+(i*197u%7)%3)input[i]=1;
    for(unsigned profile=0;profile<=PS_SEPARATOR_WD1003;profile++){
        CHECK(!clock_test(profile));
        CHECK(!track_test(profile,0));
        CHECK(!track_test(profile,1));
    }
    puts("Timed pulses, PLL, independent clocks, retry thresholds and holdover passed.");
    return 0;
}
