/* SPDX-License-Identifier: GPL-2.0-or-later
 * WRITE DATA timing and READ DATA clock recovery belong to the controller.
 * WD1002-SHD OEM, section 6 (separator, reference and write precomp):
 * https://bitsavers.trailing-edge.com/pdf/westernDigital/WD100x/79-000004_WD1002-SHD_OEM_Manual_Aug1984.pdf#page=38
 * WD1003-WA2 U101 WD10C20A separator, Y101 10 MHz crystal:
 * https://bitsavers.trailing-edge.com/pdf/westernDigital/pc_disk_controller/WD1003/WD1003-WA2_Parts_List_198603.pdf#page=18
 * Two loop gains for preamble acquisition / tracking: US4231071A.
 * ST-225 OEM rev F table 3: early/late precomp on close MFM pairs.
 * https://retrocmp.de/hdd/seagate/Seagate_ST225_OEM-Manual_Oct85_OCR.pdf#page=37
 */
#include "ps_separator.h"
#include "ps_flux.h"
#include <math.h>
#include <string.h>

/* The generic profile keeps the previous separator loop. The XT discrete
 * and WD1003-style profiles are estimates, not measured board constants.
 * Normalized phase gain and frequency gain are per received transition.
 * A prolonged missing-pulse interval lets the VCO coast before reacquiring.
 * The generic loop retains its previous holdover behavior. */
typedef struct {
    double acquire_kp,acquire_ki,track_kp,track_ki,pull;
    unsigned train,gap;
} Loop;
static const Loop loops[]={
    { .66,.16,.32,.057,.080,16,0 },
    { .62,.14,.36,.065,.065,24,16 },
    { .69,.17,.29,.047,.075,16,16 }
};

double ps_separator_arrival(const uint8_t *cells,unsigned count,unsigned i,
                            unsigned gap,double precomp_cells)
{
    if(i>=count)return count;
    if(!gap)gap=2;
    int before=i>=gap && cells[i-gap];
    int after=gap<count-i && cells[i+gap];
    return i+.5+(after-before)*precomp_cells;
}

int ps_separator_init(ps_separator *s,unsigned model,double reference_hz,
                      uint64_t gate_open_ps,double delay_ns,unsigned attempt)
{
    if(!s || model>=sizeof loops/sizeof *loops || attempt>2 ||
       !(reference_hz>=1e5 && reference_hz<=2e9) || !(delay_ns>=0 && delay_ns<=5000))return 0;
    const Loop *p=loops+model;
    memset(s,0,sizeof *s);
    s->previous_ps=gate_open_ps;
    s->cells_per_ps=reference_hz*1e-12;
    s->phase=-.5-delay_ns*1e-9*reference_hz;
    s->rate=1;
    s->acquire_kp=p->acquire_kp;
    s->acquire_ki=p->acquire_ki;
    s->acquire_edges=p->train;
    s->reacquire_gap=p->gap;
    /* On the more sensitive retry settings the peak jitter is higher.
     * Narrow the tracking loop while retaining full acquisition gain. */
    double bandwidth=attempt==0?1:attempt==1?.88:.75;
    s->track_kp=p->track_kp*bandwidth;
    s->track_ki=p->track_ki*bandwidth*bandwidth;
    s->pull=p->pull;
    return 1;
}

int ps_separator_accept(ps_separator *s,uint64_t time_ps,int64_t *cell)
{
    if(!s||!cell||!s->cells_per_ps||time_ps<s->previous_ps||
       (s->pulses&&time_ps==s->previous_ps))return 0;
    /* Subtract integer timestamps before converting to double. Split
     * integer and fractional VCO phase to avoid drift across long runs.
     * Even a full uint64_t time span at 2 GHz is below 4e16 cells. */
    const double dt=(time_ps-s->previous_ps)*s->cells_per_ps;
    const double advance=s->phase+dt*s->rate;
    const int64_t integer=advance>=-.5?(int64_t)(advance+.5):(int64_t)floor(advance+.5);
    const double err=advance-integer;
    int acquire=s->pulses<s->acquire_edges || (s->reacquire_gap&&dt>s->reacquire_gap);
    s->previous_ps=time_ps;
    ++s->pulses;
    s->cell+=integer;
    s->phase=err*(1-(acquire?s->acquire_kp:s->track_kp));
    if(dt>.5){
        s->rate-=(acquire?s->acquire_ki:s->track_ki)*err/dt;
        if(s->rate<1-s->pull)s->rate=1-s->pull;
        if(s->rate>1+s->pull)s->rate=1+s->pull;
    }
    if(fabs(err)>s->max_error)s->max_error=fabs(err);
    *cell=s->cell;
    return 1;
}

typedef struct {
    ps_separator pll;
    uint8_t *cells;
    uint32_t count,clipped;
} Window;

static int receive(void *user,uint64_t time_ps,double signed_mv)
{
    Window *w=user;
    int64_t i;
    (void)signed_mv;
    if(!ps_separator_accept(&w->pll,time_ps,&i))return 0;
    if(i<0||i>=w->count||w->cells[i])++w->clipped;
    else w->cells[i]=1;
    return 1;
}

int ps_flux_read_retry(const ps_flux_config *c,const ps_flux_transition *flux,
                       uint32_t n,uint8_t *cells,uint32_t count,ps_flux_stats *stats,
                       unsigned attempt)
{
    if(!c||!cells||!count||count>65535||!stats)return 0;
    Window w;
    double hz=c->separator_hz==0?c->clock_hz:c->separator_hz;
    if(!ps_separator_init(&w.pll,c->separator,hz,0,c->rise_ns,attempt))return 0;
    memset(cells,0,count);
    w.cells=cells;w.count=count;w.clipped=0;
    if(!ps_flux_detect(c,flux,n,attempt,receive,&w,stats))return 0;
    stats->detected-=w.clipped;
    stats->rejected+=w.clipped;
    stats->clock_ppm=(w.pll.rate-1)*1e6;
    stats->max_shift_ns=w.pll.max_error*1e9/hz;
    return 1;
}

int ps_flux_read(const ps_flux_config *c,const ps_flux_transition *flux,
                 uint32_t n,uint8_t *cells,uint32_t count,ps_flux_stats *stats)
{
    return ps_flux_read_retry(c,flux,n,cells,count,stats,0);
}
