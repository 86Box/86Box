/* SPDX-License-Identifier: GPL-2.0-or-later
 * Drive-side startup models. Source figures and assumptions in SCSI.md. */
#include "ps_internal.h"
#include "ps_cheetah.h"
#include <string.h>

enum { GENERIC, NEC, IBM, ATLAS, CHEETAH, ST225N };
struct scsi_mechanism {
    const char *name;
    unsigned family, rpm, passes;
    double diagnostics, inertia, amps, kt, turns;
};
/* Effective shaft parameters, not component measurements. The two
 * Cheetah packs have different current plateaus and calibration lengths. */
static const struct scsi_mechanism models[]={
    {"",GENERIC,0,1,0,0,0,0,3},
    {"D3835",NEC,3600,1,.25,1.9e-4,1.8,.013,24},
    {"D3841",NEC,3600,1,.25,1.9e-4,1.8,.013,24},
    {"D3855",NEC,3456,1,.25,2.1e-4,1.8,.013,24},
    {"D3856",NEC,3456,1,.25,2.1e-4,1.8,.013,24},
    {"D3861",NEC,3573,1,.25,2.1e-4,1.8,.013,24},
    {"D3872",NEC,3600,1,.25,2.4e-4,1.8,.013,24},
    {"D3881",NEC,3600,1,.25,2.4e-4,1.8,.013,24},
    {"D5852",NEC,3573,1,.25,3.8e-4,2.2,.015,24},
    {"D5862",NEC,3573,1,.25,4.2e-4,2.2,.015,24},
    {"D5882",NEC,3573,1,.25,4.6e-4,2.2,.015,24},
    {"D5892",NEC,3603,1,.25,5.0e-4,2.2,.015,24},
    {"DPES30540",IBM,5400,1,.55,2.53e-4,1.8,.011,72},
    {"DPES30810",IBM,5400,1,.55,3.14e-4,1.8,.011,72},
    {"DPES31080",IBM,5400,1,.55,3.14e-4,1.8,.011,72},
    {"XC09L011",ATLAS,7200,2,.4,6.0e-5,2.2,.010,32},
    {"XC18L011",ATLAS,7200,4,.4,9.0e-5,2.2,.010,32},
    {"XC36L011",ATLAS,7200,8,.4,1.5e-4,2.2,.010,32},
    {"ST39103LW",CHEETAH,10000,6,1.5,4.3e-5,1.5,.0085,200},
    {"ST39103LWV",CHEETAH,10000,6,1.5,4.3e-5,1.5,.0085,200},
    {"ST39133LWV",CHEETAH,10000,6,1.5,4.3e-5,1.5,.0085,200},
    {"ST318203LW",CHEETAH,10000,12,2,8.0e-5,1.4,.0085,200},
    {"ST318203LWV",CHEETAH,10000,12,2,8.0e-5,1.4,.0085,200},
    {"ST318233LWV",CHEETAH,10000,12,2,8.0e-5,1.4,.0085,200},
    {"ST225N",ST225N,3600,3,0,6.25e-4,2.2,.011,0}
};

ps_drive *ps_scsi_create(ps_config *c,const char *preset)
{
    if (!c || c->kind!=PS_HDD) return NULL;
    const struct scsi_mechanism *p=models;
    for (unsigned i=1;preset && i<sizeof(models)/sizeof(*models);i++)
        if (!strcmp(preset,models[i].name)) { p=&models[i]; break; }
    if (p->family==ST225N) {
        ps_config pack;
        if (!ps_profile_config(&pack,"seagate-st225",c->sample_rate)) return NULL;
        pack.fidelity=c->fidelity;
        pack.seed=c->seed;
        if (c->wind_gain!=1) pack.wind_gain=c->wind_gain;
        *c=pack;
    }
    if (p->rpm) {
        c->nominal_rpm=p->family==CHEETAH ? 10016 : p->rpm;
        if (p->family==CHEETAH) c->track_pitch_mm=(c->outer_mm-c->inner_mm)/9800.;
        c->max_current=p->amps;
        c->torque_constant=p->kt;
        c->inertia=p->inertia;
    }
    ps_drive *d=ps_create(c);
    if (!d) return NULL;
    d->scsi.model=p;
    if (p->family==CHEETAH) ps_set_travel(d,9801,700,12200);
    ps_reset(d);
    return d;
}

enum { B227_SIZE=0x43400 };

const char *ps_scsi_load_file(const ps_drive *d,uint32_t *size)
{
    const struct scsi_mechanism *p=d ? d->scsi.model : NULL;
    if (size) *size=0;
    if (!p || p->family!=CHEETAH) return NULL;
    /* IBM B227 covers 18LP. The Ultra160 variants use different code. */
    if (strcmp(p->name,"ST39103LW") && strcmp(p->name,"ST39103LWV") &&
        strcmp(p->name,"ST318203LW") && strcmp(p->name,"ST318203LWV")) return NULL;
    if (size) *size=B227_SIZE;
    return "b227.lod";
}

uint32_t ps_scsi_signals(const ps_drive *d)
{
    return d ? d->scsi.signals : 0;
}

uint32_t ps_scsi_last_seek(const ps_drive *d)
{
    return d ? d->scsi.last_seek : 0;
}

int ps_scsi_load(ps_drive *d,const uint8_t *rom,uint32_t size,const uint8_t *overlay,uint32_t bytes)
{
    if (!d || d->s.frame || !rom || !d->scsi.model || d->scsi.cheetah) return 0;
    if (d->scsi.model->family==ST225N) return st225n_load(d,rom,size,overlay,bytes);
    if (!ps_scsi_load_file(d,NULL)) return 0;
    if (!overlay && !bytes && size==B227_SIZE) {
        /* Verify both record headers as well as their payloads. No
         * offsets or lengths from an unverified file enter the mapper. */
        if (ps_cheetah_crc32(rom,size)!=0xdd466b74u) return 0;
        overlay=rom+0x200;
        bytes=0x3000;
        rom+=0x3400;
        size=0x40000;
    }
    if (!overlay || size!=0x40000 || bytes!=0x3000) return 0;
    d->scsi.cheetah=ps_cheetah_create(rom,size,overlay,bytes);
    if (!d->scsi.cheetah) return 0;
    ps_scsi_reset(d);
    return 1;
}

int ps_get_scsi(const ps_drive *d,ps_scsi_state *state)
{
    if (!d || !d->scsi.model || !state) return 0;
    *state=d->scsi.status;
    return 1;
}

void ps_scsi_reset(ps_drive *d)
{
    ps_scsi *m=&d->scsi;
    const struct scsi_mechanism *p=m->model;
    struct st225n *board=m->board;
    ps_cheetah *cheetah=m->cheetah;
    *m=(ps_scsi){.model=p,.board=board,.cheetah=cheetah};
    if (board) { st225n_reset(board); m->status.firmware=PS_SCSI_8051; }
    if (cheetah) { ps_cheetah_reset(cheetah); m->status.firmware=PS_SCSI_C166; }
    /* ST225N boots at cylinder zero. VCM packs unload inboard. */
    m->goal=p->family==ST225N ? d->c.outer_mm : d->c.inner_mm;
    d->s.radius=d->step_pos=m->goal;
    d->s.seek_busy=0;
}

static double stepper(ps_drive *d,double dest,int speed)
{
    ps_scsi *m=&d->scsi;
    const ps_config *c=&d->c;
    unsigned target=(unsigned)lround((c->outer_mm-dest)/c->track_pitch_mm);
    int startup=m->status.phase!=PS_SCSI_READY;
    d->mfm.io.bipolar=d->s.revolutions-d->mfm.start_turn<41 && d->s.rpm<.75*c->nominal_rpm;
    if (m->board && !m->status.fault) {
        if (st225n_tick(d,target)) {
            m->timer=0;
            if (speed && d->s.locked) m->status.phase=PS_SCSI_READY;
            d->s.seek_busy=0;
            return m->goal;
        }
        if (speed) m->timer+=d->dt;
        if (m->timer<4 && !m->status.fault) {
            d->s.seek_busy=1;
            return m->goal;
        }
        m->status.fault=1;
        m->status.firmware=0;
        m->timer=0;
    }
    /* Unavailable / failed ROM. Same three diagnostic destinations
     * from the marker-7 overlay, approximate step intervals. */
    if (!speed) return m->goal;
    static const unsigned test[]={512,60,0};
    if (startup) target=test[m->pass];
    int delta=(int)target-(int)lround((c->outer_mm-m->goal)/c->track_pitch_mm);
    m->timer-=d->dt;
    d->s.seek_busy=1;
    if (m->timer<=0) {
        if (delta) {
            int dir=delta>0 ? 1 : -1;
            m->goal-=dir*c->track_pitch_mm;
            d->s.step_impulse=-dir;
            ++d->s.steps;
            m->timer=(delta==dir) ? .019 : .00021;
        } else if (!startup || m->pass==2) {
            if (d->s.locked) m->status.phase=PS_SCSI_READY;
            d->s.seek_busy=0;
        } else ++m->pass;
    }
    return m->goal;
}

/* Only decoded board outputs take over a loop. A running CPU by itself
 * says nothing about spindle enable, VCM position or drive readiness. */
static void cheetah_tick(ps_drive *d)
{
    ps_scsi *m=&d->scsi;
    const double span=d->c.outer_mm-d->c.inner_mm;
    ps_cheetah_output o={0};
    ps_cheetah_tick(m->cheetah,&d->s,&d->c,&o);
    m->status.pc=o.pc;
    m->status.cycles=o.cycles;
    m->timer+=d->dt;
    /* Keep an incomplete board or unsupported boot path from blocking
     * a guest forever. A mechanical stall still prevents actual lock. */
    if (o.fault || (!(o.flags&PS_CHEETAH_MOTOR) && m->timer>4) ||
        (m->timer>35 && m->status.phase!=PS_SCSI_READY)) {
        m->status.fault=o.fault ? o.fault : 0xff;
        m->status.firmware=PS_SCSI_MODEL;
        m->signals=0;
        m->inhibit=0;
        m->pass=0;
        m->dwell=0;
        return;
    }
    m->signals=0;
    if (o.flags&PS_CHEETAH_MOTOR) {
        m->signals|=PS_SCSI_MOTOR;
        m->motor_rpm=ps_clip(o.rpm,0,d->c.nominal_rpm);
        m->inhibit=0;
    } else m->inhibit=d->dt;
    if (o.flags&PS_CHEETAH_POSITION) {
        m->service_wait=0;
        m->signals|=PS_SCSI_POSITION;
        m->goal=d->c.outer_mm-ps_clip(o.position,0,1)*span;
    }
    if (o.flags&PS_CHEETAH_READY) m->signals|=PS_SCSI_DRIVE_READY;
}

/* Fit the same force/current solver to Table 2 of the 18LP manual.
 * The reference stroke in this model is 27 mm. A write uses a lower
 * velocity ceiling and more time inside the position-error window.
 * Retain the same available force in both directions. */
int ps_scsi_is_18lp(const ps_drive *d)
{
    return d->scsi.model && d->scsi.model->family==CHEETAH;
}

int ps_scsi_travel(ps_drive *d,int writing)
{
    if (!ps_scsi_is_18lp(d)) return 0;
    const double span=d->c.outer_mm-d->c.inner_mm;
    d->c.track_pitch_mm=span/9800;
    d->c.max_velocity=(writing ? 2490 : 2650)*span/27;
    d->acceleration_limit=5.8e6*span/27;
    d->servo_rate=writing ? 4600 : 5700;
    d->settle_hold=writing ? .00018 : .000115;
    d->audio.inv_velocity=1/d->c.max_velocity;
    return 1;
}

/* Once qualified, the host owns SCSI transport. Park the startup CPU
 * and dispatch radial moves through the firmware's seek packing code.
 * The private task only reads flash. No drive RAM is modified here. */
static double host_seek(ps_drive *d,double dest)
{
    ps_scsi *m=&d->scsi;
    const ps_config *c=&d->c;
    if (dest!=m->request_mm) {
        ps_scsi_travel(d,d->cmd.gate==PS_WRITE);
        const unsigned track=(unsigned)lround((c->outer_mm-dest)/c->track_pitch_mm);
        unsigned command=0,target=track,ticks=0;
        if (m->cheetah && !m->status.fault) {
            ticks=ps_cheetah_seek(m->cheetah,track,d->cmd.gate,&target,&command);
            if (!ticks || ((command&0x3f)!=0x15 && (command&0x3f)!=0x25)) {
                m->status.fault=0xfe;
                m->status.firmware=PS_SCSI_MODEL;
                m->signals=0;
                target=track;
            } else {
                m->signals|=PS_SCSI_HOST_SEEK;
                m->status.cycles+=ticks;
                m->last_seek=(command<<16)|target;
            }
        }
        m->request_mm=dest;
        /* The manual includes 200 us command processing, of which
         * the measured ROM dispatch is a part. Never charge it twice. */
        m->dispatch_time=dest==m->goal ? 0 : fmax(.0002,(double)ticks/PS_CHEETAH_HZ);
        /* Preserve sub-track offsets used by the continuous host API. */
        m->pending_mm=ps_clip(dest+((double)track-target)*c->track_pitch_mm,c->inner_mm,c->outer_mm);
    }
    if (m->dispatch_time>0) {
        m->dispatch_time-=d->dt;
        d->s.seek_busy=1;
    } else {
        d->s.seek_busy=0;
        m->goal=m->pending_mm;
    }
    return m->goal;
}

double ps_scsi_tick(ps_drive *d,double dest)
{
    ps_scsi *m=&d->scsi;
    const struct scsi_mechanism *p=m->model;
    ps_state *s=&d->s;
    if (!s->target_rpm) {
        if (m->status.phase!=PS_SCSI_STOPPED) {
            /* Retract under the existing force/current limits. */
            m->status.phase=PS_SCSI_STOPPED;
            m->goal=p->family==ST225N ? d->c.outer_mm : d->c.inner_mm;
            m->inhibit=0;
            m->signals=0;
            d->mfm.io.bipolar=0;
            s->seek_busy=0;
        }
        return m->goal;
    }
    if (m->status.phase==PS_SCSI_STOPPED) {
        if (p->family==CHEETAH) ps_scsi_travel(d,0);
        d->mfm.start_turn=s->revolutions;
        if (m->board) st225n_reset(m->board);
        if (m->cheetah) ps_cheetah_reset(m->cheetah);
        m->status=(ps_scsi_state){.phase=PS_SCSI_SPINUP,
            .firmware=m->cheetah ? PS_SCSI_C166 : m->board ? PS_SCSI_8051 : PS_SCSI_MODEL};
        m->pass=0;
        m->timer=m->dwell=0;
        m->request_mm=-1;
        m->dispatch_time=0;
        m->last_seek=0;
        m->service_wait=m->cheetah ? 1 : 0;
        m->inhibit=m->cheetah ? 0 : p->diagnostics;
    }
    if (m->inhibit>0) m->inhibit-=d->dt;
    if (p->family==CHEETAH && m->status.phase==PS_SCSI_READY) return host_seek(d,dest);
    if (m->cheetah && !m->status.fault) cheetah_tick(d);
    int speed=fabs(s->rpm-s->target_rpm)<.01*s->target_rpm && m->inhibit<=0;
    if (speed && m->status.phase==PS_SCSI_SPINUP) m->status.phase=PS_SCSI_CALIBRATE;
    if (p->family==ST225N) return stepper(d,dest,speed);
    if (speed && (m->signals&PS_SCSI_DRIVE_READY) && s->locked && !(s->faults&PS_FAULT_TRACKING))
        m->status.phase=PS_SCSI_READY;
    if (m->signals&PS_SCSI_POSITION) return m->goal;
    if (m->status.phase==PS_SCSI_READY) return dest;
    if (!speed) { m->dwell=0; return m->goal; }
    /* Allow the servo to perform the firmware's first service seek
     * before starting the modeled calibration of the remaining faces. */
    if (!m->status.fault && m->service_wait>0) {
        m->service_wait-=d->dt;
        return m->goal;
    }
    /* Accumulate actual revolutions only with closed tracking. Alternate
     * calibration radii per surface, finally capture the outer cylinder.
     * OEM manuals specify calibration, not the exact radial pattern. */
    double position=m->pass+1==p->passes ? 0 : (m->pass&1 ? .75 : .25);
    double goal=d->c.outer_mm-position*(d->c.outer_mm-d->c.inner_mm);
    if (goal!=m->goal) {
        m->goal=goal;
        d->settle=0;
        m->dwell=0;
    } else if (s->locked && !(s->faults&PS_FAULT_TRACKING)) {
        m->dwell+=s->rpm*d->dt/60;
        if (m->dwell>=p->turns && ++m->pass==p->passes)
            m->status.phase=PS_SCSI_READY;
    } else m->dwell=0;
    return m->goal;
}
