/* SPDX-License-Identifier: GPL-2.0-or-later
 * Drive-local MFM electronics. Host address translation and data transfer
 * stay in 86Box. A ROM and the reduced controller use the same follower. */
#include "ps_internal.h"
#include "ps_cheetah.h"
#include "mfm_fw.h"
#include "mini_fw.h"
#include <stdlib.h>
#include <string.h>

enum { POWER_UP, HOME, IDLE, BUFFER, TRAVEL, SETTLE };
struct mfm_profile {
    const char *name, *filename;
    uint32_t size, crc;
    unsigned type, tracks, heads, index_count;
    double adjacent, average, maximum; /* ms including settle */
};
static const struct mfm_profile models[] = {
    {"seagate-st412", "ST412.bin",2048,0x41a3ef1f,PS_MFM_ST412,306,4,660,18,85,205},
    {"seagate-st225", "ST225-reconstructed.bin",2048,0xc5571f55,PS_MFM_ST225,615,4,40,20,65,150},
    {"seagate-st251", "ST251.bin",4096,0x6c517982,PS_MFM_ST251,820,6,0,8,40,95},
    {"miniscribe-4020","40216-12_2516.BIN",2048,0x85986443,PS_MFM_M4020,480,4,0,18,120,310},
    {"miniscribe-8425",NULL,0,0,PS_MFM_M8425,615,4,0,15,68,152}
};

static unsigned track(const ps_drive *d,double mm)
{
    return (unsigned)lround((d->c.outer_mm-mm)/d->c.track_pitch_mm);
}

void ps_mfm_init(ps_drive *d)
{
    if (d->c.kind!=PS_ST506 || !d->mfm_controller) return;
    ps_mfm *m=&d->mfm;
    for (unsigned i=0;i<sizeof(models)/sizeof(*models);i++) {
        if (d->mfm_controller!=models[i].type) continue;
        /* Edited geometry may no longer fit the controller's cylinder range. */
        if (d->audio.has_custom_voice && track(d,d->c.inner_mm)+1!=models[i].tracks)
            return;
        m->spec=&models[i];
        break;
    }
    if (!m->spec) return;
    m->io.rate=d->c.sample_rate;
    m->io.cylinders=m->spec->tracks;
    m->io.steps_per_track=1;
    d->s.track_zero=!track(d,d->s.radius);
    if (m->seagate) mfm_fw_reset(m->seagate);
    if (m->mini) mini_fw_reset(m->mini);
}

void ps_mfm_close(ps_drive *d)
{
    st225n_free(d->scsi.board);
    d->scsi.board=NULL;
    ps_cheetah_free(d->scsi.cheetah);
    d->scsi.cheetah=NULL;
    if (d->mfm.seagate) mfm_fw_destroy(d->mfm.seagate);
    if (d->mfm.mini) mini_fw_destroy(d->mfm.mini);
    d->mfm.seagate=NULL;
    d->mfm.mini=NULL;
}

/* Forecasting takes an independent copy of the processor and peripherals. */
int ps_mfm_copy(ps_drive *dst,const ps_drive *src)
{
    if (src->scsi.board) return (dst->scsi.board=st225n_clone(src->scsi.board))!=NULL;
    if (src->scsi.cheetah) return (dst->scsi.cheetah=ps_cheetah_clone(src->scsi.cheetah))!=NULL;
    if (src->mfm.seagate) return (dst->mfm.seagate=mfm_fw_clone(src->mfm.seagate))!=NULL;
    if (src->mfm.mini) return (dst->mfm.mini=mini_fw_clone(src->mfm.mini))!=NULL;
    return 1;
}

const char *ps_mfm_rom_name(const ps_drive *d)
{
    return d && d->mfm.spec ? d->mfm.spec->filename : NULL;
}

int ps_mfm_load(ps_drive *d,const uint8_t *rom,uint32_t length)
{
    if (!d || d->s.frame || !rom || !ps_mfm_rom_name(d)) return 0;
    ps_mfm *m=&d->mfm;
    const struct mfm_profile *p=m->spec;
    if (length!=p->size || m->seagate || m->mini) return 0;
    uint32_t crc=~0u;
    for (uint32_t j=0;j<length;j++) {
        crc^=rom[j];
        for (int k=0;k<8;k++) crc=(crc>>1)^(crc&1 ? 0xedb88320u : 0);
    }
    if (~crc!=p->crc) return 0;
    if (p->type==PS_MFM_M4020) m->mini=mini_fw_create(p->name,rom,length);
    else m->seagate=mfm_fw_create(p->name,rom,length);
    return m->mini || m->seagate;
}

int ps_mfm_rest(ps_drive *d,uint32_t cylinder)
{
    if (!d) return 0;
    if (d->index_recal) return ps_st506_rest(d,cylinder);
    if (!d->mfm.spec || d->s.frame || d->s.target_rpm || cylinder>=d->mfm.spec->tracks) return 0;
    d->s.radius=d->step_pos=d->cmd.radius_mm=d->c.outer_mm-cylinder*d->c.track_pitch_mm;
    d->s.track_zero=!cylinder;
    return 1;
}

int ps_get_mfm(const ps_drive *d,ps_mfm_state *s)
{
    if (!d || !s || (!d->mfm.spec&&!d->index_recal)) return 0;
    const ps_mfm *m=&d->mfm;
    const struct drive_fw_io *io=&m->io;
    memset(s,0,sizeof(*s));
    s->source=d->index_recal ? PS_MFM_PROM : m->fallback ? PS_MFM_FALLBACK :
              (m->seagate||m->mini) ? PS_MFM_ROM : PS_MFM_MODEL;
    s->cylinders=m->spec ? m->spec->tracks : 153;
    s->heads=m->spec ? m->spec->heads : 4;
    s->sectors=17;
    s->cylinder=track(d,d->s.radius);
    s->target=track(d,d->cmd.radius_mm);
    const uint32_t pins=ps_hdd_lines(d);
    s->ready=!!(pins & PS_HDD_READY);
    s->index=d->index_recal ? d->s.phase<.003 && d->s.rpm>0 : io->index;
    s->seek_complete=!!(pins & PS_HDD_SEEK_COMPLETE);
    s->phase=d->index_recal ? (unsigned)lround((d->c.outer_mm-d->step_pos)*2/d->c.track_pitch_mm)%8 :
             s->source==PS_MFM_ROM ? io->phase : m->phase;
    s->host_steps=m->host_steps;
    s->pc=io->pc; s->status=io->status; s->cycles=io->cycles;
    s->rom_ready=io->ready; s->rom_phase=io->phase; s->rom_steps=m->rom_steps;
    return 1;
}

static void pulse(ps_drive *d,int motion,unsigned scale)
{
    ps_mfm *m=&d->mfm;
    ps_state *s=&d->s;
    const ps_config *c=&d->c;
    if (!motion || !scale) return;
    m->phase=(m->phase+(unsigned)motion)&7u;
    m->since_phase=0;
    /* Calibration sweeps and damping reversals extend beyond the data
     * cylinders. Keep the winding count even at the edge of the medium. */
    m->winding_track+=(double)motion/scale;
    double next=c->outer_mm-c->track_pitch_mm*m->winding_track;
    if (next>c->outer_mm+.1*c->track_pitch_mm || next<c->inner_mm-.1*c->track_pitch_mm)
        s->impact=fmax(s->impact,.12);
    d->step_pos=ps_clip(next,c->inner_mm,c->outer_mm);
    s->step_impulse=motion>0 ? -1 : 1;
    s->steps+=(unsigned)abs(motion);
}

/* Fit a buffered acceleration and braking ramp through adjacent, mean
 * (one-third stroke), and full-stroke access. Each interval carries
 * its fractional sample error forward. The physical lock can take longer. */
static void begin_seek(ps_drive *d,unsigned goal)
{
    ps_mfm *m=&d->mfm;
    const struct mfm_profile *p=m->spec;
    int delta=(int)goal-(int)track(d,d->step_pos);
    m->target=goal;
    m->direction=delta>0 ? 1 : -1;
    m->remaining=m->total=(unsigned)abs(delta);
    m->delay=0;
    m->deadline=m->age+.8;
    m->stage=delta ? BUFFER : IDLE;
    if (m->total<2) return;
    double x=(m->total-1.)/(p->tracks-2.);
    double bend=p->average-(p->maximum+2*p->adjacent)/3;
    double ms=(p->maximum-p->adjacent)*x+4.5*bend*x*(1-x);
    double duration=ms*.001-(m->total-1)*.00005;
    /* Symmetric linear period ramps, normalized over all intervals. */
    unsigned n=m->total-1;
    double sum=(n/2)*((n-1)/2);
    m->stride=duration/(1.6*n-2.4*sum/n);
}

static void controller(ps_drive *d,unsigned goal,int native)
{
    ps_mfm *m=&d->mfm;
    const struct mfm_profile *p=m->spec;
    struct drive_fw_io *io=&m->io;
    if (!m->ready) {
        if (native) {
            if (io->ready && io->seek_complete && io->at_speed && m->since_phase>.004 &&
                !(d->s.faults&PS_FAULT_TRK0)) {
                m->winding_track=0;
                d->step_pos=d->c.outer_mm;
                m->ready=1;
                m->stage=IDLE;
            }
        } else if (io->at_speed && d->s.revolutions-m->start_turn>=p->index_count) {
            if (m->stage==POWER_UP) {
                m->stage=HOME;
                m->delay=0;
            }
            if (m->delay<=0 && track(d,d->step_pos)>0) {
                pulse(d,-1,1);
                m->delay+=p->type==PS_MFM_ST412 ? .003 : .0006;
            }
            if (io->track_zero && m->since_phase>.015) {
                m->ready=1;
                m->stage=IDLE;
            }
        }
        return;
    }
    if (m->stage==IDLE) {
        if (goal!=track(d,d->step_pos)) begin_seek(d,goal);
        else return;
    }
    if (m->stage==BUFFER && m->delay<=0) {
        io->step=1;
        io->inward=m->direction>0;
        m->host_steps++;
        if (--m->remaining) {
            double period=!native ? .00005 : p->type==PS_MFM_ST225 ? .000020 :
                          p->type==PS_MFM_ST251 ? .000035 : .00005;
            if (p->type==PS_MFM_ST412) period=fmax(period,ceil(.000025/d->dt)*d->dt);
            m->delay+=fmax(period,d->dt);
        }
        else {
            m->delay+=p->type==PS_MFM_ST251 ? .00007 : .00025;
            m->remaining=m->total;
            m->stage=TRAVEL;
        }
    } else if (m->stage==TRAVEL && native) {
        if (io->seek_complete && m->since_phase>.001 && track(d,d->step_pos)==m->target)
            m->stage=IDLE;
    } else if (m->stage==TRAVEL && m->delay<=0) {
        pulse(d,m->direction,1);
        if (!--m->remaining) {
            m->delay+=p->adjacent*.001-.002-(p->type==PS_MFM_ST251 ? .00007 : .00025);
            m->stage=SETTLE;
        } else {
            unsigned k=m->total-m->remaining-1;
            m->delay+=m->stride*(1.6-2.4*fmin(k,m->remaining-1)/(m->total-1));
        }
    } else if (m->stage==SETTLE && m->delay<=0) m->stage=IDLE;
}

void ps_mfm_tick(ps_drive *d,double dest)
{
    ps_mfm *m=&d->mfm;
    ps_state *s=&d->s;
    struct drive_fw_io *io=&m->io;
    if (!s->target_rpm) {
        if (m->powered) {
            struct mfm_fw *a=m->seagate;
            struct mini_fw *b=m->mini;
            memset(m,0,sizeof(*m)); m->seagate=a; m->mini=b;
            ps_mfm_init(d);
        }
        s->seek_busy=0;
        return;
    }
    if (!m->powered) {
        m->powered=1;
        m->winding_track=track(d,d->step_pos);
        m->start_turn=m->last_turn=s->revolutions;
        m->deadline=25;
    }
    m->age+=d->dt;
    m->since_phase+=d->dt;
    m->delay-=d->dt;
    if (s->revolutions!=m->last_turn) {
        m->last_turn=s->revolutions;
        m->index_time=.00008;
    }
    io->powered=1;
    io->rpm=s->rpm;
    io->index=m->index_time>0;
    m->index_time-=d->dt;
    io->at_speed=fabs(s->rpm-s->target_rpm)<(m->spec->type==PS_MFM_ST251?.005:.01)*s->target_rpm;
    io->cylinder=track(d,s->radius);
    io->target=track(d,dest);
    io->track_zero=s->track_zero=!io->cylinder && !(s->faults&PS_FAULT_TRK0);
    if (m->seagate && !m->fallback)
        io->track_zero=m->winding_track<=0 && !(s->faults&PS_FAULT_TRK0);
    io->settled=m->since_phase>.002 && fabs(s->velocity)<.003*d->c.max_velocity;
    io->gate=d->cmd.gate;
    io->step=0;
    io->motion=0;
    int native=(m->seagate||m->mini) && !m->fallback;
    if (!native) io->bipolar=m->spec->type==PS_MFM_ST225 && s->revolutions-m->start_turn<41;
    if (native && (io->status || io->fault || (m->stage!=IDLE && m->age>m->deadline))) {
        m->fallback=1;
        io->bipolar=0;
        native=0;
        m->stage=m->ready ? IDLE : POWER_UP;
        m->winding_track=track(d,d->step_pos);
        d->step_pos=d->c.outer_mm-m->winding_track*d->c.track_pitch_mm;
    }
    controller(d,io->target,native);
    if (native) {
        if (m->seagate) mfm_fw_tick(m->seagate,io);
        else mini_fw_tick(m->mini,io);
        if (io->motion) {
            m->rom_steps+=(unsigned)abs(io->motion);
            pulse(d,io->motion,io->steps_per_track);
        }
    }
    if (m->stage==HOME && !io->track_zero && !track(d,d->step_pos) && m->since_phase>.5)
        s->equipment_check=1;
    s->seek_busy=!m->ready || m->stage!=IDLE || !io->at_speed ||
                 fabs(d->step_pos-dest)>.4*d->c.track_pitch_mm;
}
