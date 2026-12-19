/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_internal.h"
#include "ps_master.h"
#include "ps_optical_channel.h"
#include "ps_optical_media.h"
#include "ps_leadin.h"
#include <string.h>

static unsigned ones(unsigned v)
{
    v-=((v>>1)&85);
    v=(v&51)+((v>>2)&51);
    return (v+(v>>4))&15;
}

/* Integrate both transition density and NRZI mark occupancy. Do not
 * sample the MHz carrier at audio rate. The origin of polarity is
 * conventional, so the detector uses absolute duty imbalance. */
int ps_86o_signal(ps_86o *im,uint32_t lba,int leadin,ps_optical_signal *out)
{
    if(!im || !out) return 0;
    const unsigned kind=ps_86o_kind(im);
    const int cd=kind==PS_CD;
    const unsigned width=cd?49:31;
    const unsigned bins=cd?147:156;
    uint8_t bits[PS_CD_CHANNEL_BYTES];
    ps_86o_defect defects[PS_86O_MAX_DEFECTS];
    int count=0;
    if(leadin) {
        if(cd) {
            if(!ps_86o_leadin_channel(im,lba,bits,sizeof bits)) return 0;
        } else {
            uint8_t pfi[2048];
            if(!ps_86o_dvd_pfi(im,pfi) ||
               !ps_channel_encode(PS_DVD,pfi,sizeof pfi,bits,sizeof bits)) return 0;
        }
    } else {
        if(!ps_86o_transitions(im,lba,1,bits,sizeof bits)) return 0;
        count=ps_86o_defects(im,lba,defects,PS_86O_MAX_DEFECTS);
        if(count<0 || (unsigned)count>PS_86O_MAX_DEFECTS) return 0;
    }
    *out=(ps_optical_signal){.kind=kind,.bins=bins,.leadin=!!leadin,.lba=lba};
    unsigned level=0;
    for(unsigned i=0;i<bins;i++) {
        unsigned edges=0,pits=0;
        for(unsigned j=0;j<width;j++) {
            unsigned v=bits[width*i+j];
            edges+=ones(v);
            v^=v>>1; v^=v>>2; v^=v>>4;
            v^=level;
            pits+=ones(v);
            level=(v&1)?255:0;
        }
        const unsigned cells=8*width;
        out->bin[i].edges=(uint8_t)((edges*255+cells/2)/cells);
        out->bin[i].pits=(uint8_t)((pits*255+cells/2)/cells);
        out->bin[i].light=255;
    }
    for(int k=0;k<count;k++) {
        const unsigned w=8*width;
        const unsigned first=defects[k].first_cell,last=first+defects[k].cell_count;
        for(unsigned i=first/w;i*w<last && i<bins;i++) {
            unsigned a=i*w>first?i*w:first, b=(i+1)*w<last?(i+1)*w:last;
            double fraction=(double)(b-a)/w;
            out->bin[i].light=(uint8_t)(.5+out->bin[i].light*
                (1-fraction*(1-defects[k].reflectivity_q15/32768.)));
        }
    }
    return 1;
}

int ps_86o_signal_fast(ps_86o *im,uint32_t lba,ps_optical_signal *out)
{
    uint8_t data[PS_86O_MAX_BYTES];
    if(!out || lba>=ps_86o_sectors(im)) return 0;
    if(ps_master_changed(im,lba,1) || ps_86o_read(im,lba,data,sizeof data)!=2048)
        return ps_86o_signal(im,lba,0,out);
    ps_projection *p=ps_master_projection(im);
    if(!p) return 0;
    const unsigned kind=ps_86o_kind(im);
    const unsigned preset=kind==PS_CD ? 0 : (lba>>4)&15;
    if(!p->ready || p->preset!=preset) ps_project_init(p,kind,preset);
    *out=(ps_optical_signal){.kind=kind,.bins=128,.lba=lba};
    for(unsigned i=0;i<128;i++) {
        uint32_t sum=0;
        for(unsigned j=16*i;j<16*i+16;j++)
            sum+=p->symbols[data[j]^p->mask[j]];
        /* Calibrated against the 147/156-bin mastered return. The
         * balanced modulation suppresses long mark-duty excursions. */
        int de=(int)(sum&65535)-4096, dp=(int)(sum>>16)-4096;
        out->bin[i].edges=(uint8_t)ps_clip(54+de/16,0,255);
        out->bin[i].pits=(uint8_t)ps_clip(128+dp/(kind==PS_CD?28:18),0,255);
        out->bin[i].light=255;
    }
    return 1;
}

int ps_optical_observe(ps_drive *d,const ps_optical_signal *signal)
{
    if(!d || d->c.kind<PS_CD) return 0;
    ps_pickup *p=&d->pickup;
    if(signal && (signal->kind!=d->c.kind || !signal->bins ||
                  signal->bins>PS_OPTICAL_BINS)) return 0;
    p->surface.bins=0;
    p->cursor=0;
    p->reading=0;
    if(signal && (!signal->leadin || !d->loader.directory_valid)) {
        p->surface=*signal;
        /* Physical azimuth of the segment, assuming an Archimedean
         * spiral. Its starting phase is conventional on imported ISOs. */
        const double rate=d->c.kind==PS_CD ? 75. : 11.08e6/(8*2048);
        const double inner=d->c.inner_mm;
        const double length=PS_TAU*inner*d->c.nominal_rpm/(60*rate);
        const double r=sqrt(inner*inner+2*d->c.track_pitch_mm*length*signal->lba/PS_TAU);
        const double turns=2*signal->lba*length/(PS_TAU*(inner+r));
        p->arc_origin=turns-floor(turns);
    }
    else p->loss_s=0;
    return 1;
}
unsigned ps_optical_pending(const ps_drive *d)
{
    return d && d->c.kind>=PS_CD && d->pickup.surface.bins;
}

/* Use tangential distance rather than callbacks to clock the detector.
 * Once the spot enters a defect the platter continues under it even
 * after the amplifier loses lock. Integrate every traversed aperture. */
void ps_optical_spot(ps_drive *d)
{
    ps_pickup *p=&d->pickup;
    ps_optical_signal *s=&p->surface;
    double light=1,density=.22,fill=0;
    const int cd=d->c.kind==PS_CD;
    if(s->leadin && d->loader.directory_valid) s->bins=0;
    if(s->bins && !p->reading && p->state.tracking_locked && !p->carriage) {
        if(s->leadin) p->reading=!d->loader.directory_valid && d->settle>.006;
        else p->reading=d->cmd.gate==PS_READ && d->loader.directory_valid &&
             p->state.speed_stage==4 && fabs(p->state.clock_error)<.018 &&
             d->s.target_rpm>0 && fabs(d->s.rpm-d->s.target_rpm)<.02*d->s.target_rpm;
    }
    /* Analog illumination is independent of decoder readiness. Before
     * lock the actual segment sweeps past once per turn at its radius.
     * Never project the destination's defects across a coarse seek, or
     * count these unsynchronized samples toward a completed transfer. */
    const double spot=d->s.radius+.001*p->state.tracking_um;
    const double goal=s->leadin ? d->c.inner_mm : d->cmd.radius_mm;
    if(s->bins && d->s.rpm>0 && (p->reading ||
       (p->active && (s->leadin || d->loader.directory_valid) &&
        fabs(spot-goal)<.025))) {
        const double bins_per_turn=(cd?75.:11.08e6/(8*2048))*60*s->bins*spot/
                                   (d->c.nominal_rpm*d->c.inner_mm);
        double phase=d->s.phase-p->arc_origin;
        if(phase<0) phase+=1;
        double cursor=p->reading ? p->cursor : phase*bins_per_turn;
        const double end=fmin(s->bins,cursor+bins_per_turn*d->s.rpm*d->dt/60);
        if(end>cursor) {
            double weight=1/((end-cursor)*255);
            light=density=0;
            while(cursor<end) {
                unsigned i=(unsigned)cursor;
                const double next=fmin(end,i+1.);
                const double w=(next-cursor)*weight;
                light+=w*s->bin[i].light;
                density+=w*s->bin[i].edges;
                fill+=w*fabs(s->bin[i].pits-127.5);
                cursor=next;
            }
        }
        if(p->reading) {
            p->cursor=cursor;
            if(cursor>=s->bins) s->bins=0;
        }
    }
    p->light=light;
    p->density=density;
    p->fill=fill;
}
