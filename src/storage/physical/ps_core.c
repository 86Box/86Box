/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_internal.h"
#include "ps_profiles.h"
#include <stdlib.h>
#include <string.h>

/* Illustrative equivalent shaft parameters, not measured OEM specifications.
 * The belt-drive constants include the pulley ratio and reflected inertia. */
static const ps_config profiles[PS_KIND_COUNT] = {
 /* kind, rate, seed, mode, rpm, inertia, V, mount, wear, imbalance, Ipk, vmax, R, L, Kt, Rs, r0, r1, pitch, pole pairs */
 { PS_FLOPPY_35, 0, 1, 0, 300, 6.0e-6, 5,.65,.06,.10,.48, 64, 5.3,.0018,.023,.24,24.6875,39.50,.1875,6,0,0,0,0,0,1 },
 { PS_FLOPPY_525,0, 2, 0, 300, 2.4e-5,12,.73,.11,.14,.68, 96, 7.4,.0020,.043,.31,36.5125,57.15,25.4/48,3,0,0,0,0,0,1 },
 { PS_HDD,       0, 3, 0,7200, 4.7e-5,12,.62,.03,.035,1.9,1700,1.4,.00032,.0105,.16,19,46,.001,4,0,0,0,0,0,1 },
 { PS_ST506,     0, 4, 0,3600, 2.5e-4,12,.72,.16,.12,2.1,130,1.7,.0010,.019,.20,39,58,19.0/152,4,0,0,0,0,0,1 },
 { PS_ZIP,       0, 5, 0,2941, 7.5e-6, 5,.52,.08,.14,.94,600,1.6,.00065,.009,.21,23,40.5,.008,4,0,0,0,0,0,1 },
 { PS_MO,        0, 6, 0,3600, 2.2e-5,12,.56,.05,.11,1.2,370,2.9,.00065,.016,.15,22,40,.0016,4,0,0,0,0,0,1 },
 { PS_CD,        0, 7, 0, 480, 3.2e-5,12,.52,.04,.16,.80,260,2.6,.00049,.009,.22,24,58,.00160,6,0,0,0,0,0,1 },
 { PS_DVD,       0, 8, 0,1389, 3.2e-5,12,.51,.04,.12,1.1,260,2.2,.00052,.009,.22,24,58,.00074,6,0,0,0,0,0,1 }
};
uint32_t ps_version(void) { return PS_ABI_VERSION; }
int ps_defaults(ps_config *c, uint32_t kind, uint32_t rate)
{
    if (!c || kind >= PS_KIND_COUNT || rate < 22050 || rate > 192000)
        return 0;
    *c = profiles[kind];
    c->sample_rate = rate;
    return 1;
}
#define RANGE(x,a,b) ((x) >= (a) && (x) <= (b))

/* A causal, windowed sinc interpolator works on the pressure and signed
 * support load only. Its 16-tick group delay never enters the controller
 * or the sample counter. Native-rate drives bypass it entirely. */
static void converter_init(ps_converter *v,uint32_t rate)
{
    const double cutoff=.92*fmin(1.,(double)rate/PS_DRIVE_HZ);
    for (unsigned p=0; p<PS_SRC_PHASES; ++p) {
        double sum=0;
        for (unsigned i=0; i<PS_SRC_TAPS; ++i) {
            double x=i+(double)p/PS_SRC_PHASES-PS_SRC_TAPS/2;
            double arg=PS_TAU*x/PS_SRC_TAPS;
            double window=.42+.5*cos(arg)+.08*cos(2*arg);
            double sinc=x==0 ? cutoff : sin(.5*PS_TAU*x*cutoff)/(.5*PS_TAU*x);
            v->coeff[p][i]=(float)(sinc*window);
            sum+=v->coeff[p][i];
        }
        for (unsigned i=0; i<PS_SRC_TAPS; ++i)
            v->coeff[p][i]=(float)(v->coeff[p][i]/sum);
    }
}

ps_drive *ps_create(const ps_config *c)
{
    if (!c || (c->profile && (!ps_voice_get(c->profile) || ps_voice_get(c->profile)->spec.kind!=c->kind)) ||
        (c->balls && (c->balls<3 || c->balls>24 ||
         !RANGE(c->ball_ratio,.02,sin(PS_TAU/(2*c->balls))) || !RANGE(c->contact_angle,0,1.3))) ||
        c->kind >= PS_KIND_COUNT || c->fidelity > PS_DETAILED ||
        !RANGE(c->sample_rate,22050,192000) || !RANGE(c->nominal_rpm,60,18000) ||
        !RANGE(c->voltage,1,48) || !RANGE(c->inertia,1e-7,.1) ||
        !RANGE(c->wind_gain,0,4) || !RANGE(c->motor_exposure,0,1) || !RANGE(c->mounting,0,1) || !RANGE(c->wear,0,1) || !RANGE(c->imbalance,0,1) ||
        !RANGE(c->max_current,.01,12) || !RANGE(c->max_velocity,1,5000) ||
        !RANGE(c->winding_r,.01,150) || !RANGE(c->winding_l,1e-6,1) ||
        !RANGE(c->torque_constant,.0001,.25) || !RANGE(c->supply_r,0,5) ||
        !RANGE(c->inner_mm,1,120) || !RANGE(c->outer_mm,c->inner_mm+.01,200) ||
        !RANGE(c->track_pitch_mm,.00001,2) || !RANGE(c->pole_pairs,1,32))
        return NULL;
    ps_drive *d = calloc(1,sizeof(*d));
    if (d) {
        d->c = *c;
        d->output_rate=c->sample_rate;
        if (c->kind==PS_ST506 && c->sample_rate!=PS_DRIVE_HZ) {
            d->c.sample_rate=PS_DRIVE_HZ;
            d->converter=calloc(1,sizeof(*d->converter));
            if (!d->converter) { free(d); return NULL; }
            converter_init(d->converter,d->output_rate);
        }
        ps_reset(d);
    }
    return d;
}
int ps_wind_gain(ps_drive *d, double level)
{
    if (!d || !RANGE(level,0,4)) return 0;
    d->c.wind_gain=level;
    return 1;
}
int ps_set_voice(ps_drive *d, const ps_voice_spec *spec)
{
    if (!d) return 0;
    if (!spec) {
        d->audio.has_custom_voice = 0;
        memset(&d->audio.custom_voice, 0, sizeof(d->audio.custom_voice));
        ps_reset(d);
        return 1;
    }
    if (spec->mfm_controller >= PS_MFM_CONTROLLER_COUNT ||
        (spec->self_bias != 0 && spec->self_bias != 1) ||
        spec->kind >= PS_KIND_COUNT || !RANGE(spec->rpm, 60, 18000) ||
        !RANGE(spec->finish_mm, .0005, 5) || !RANGE(spec->finish_gain, 0, 2) ||
        !RANGE(spec->motor, 0, 10) || !RANGE(spec->surface, 0, 10) ||
        !RANGE(spec->step, 0, 10) || !RANGE(spec->slide, 0, 10))
        return 0;
    for (int i = 0; i < 12; i++) {
        if (!RANGE(spec->hz[i], 20, 24000) || !RANGE(spec->weight[i], -10, 10) ||
            !RANGE(spec->decay_ms[i], .2, 500))
            return 0;
    }
    for (int i = 0; i < 6; i++) {
        if (!RANGE(spec->order[i], 0, 1000) || !RANGE(spec->level[i], -2, 2))
            return 0;
    }
    d->audio.has_custom_voice = 1;
    d->audio.custom_voice = *spec;
    d->audio.custom_voice.kind = d->c.kind;
    ps_reset(d);
    return 1;
}
static void drive_release(ps_drive *d)
{
    ps_mfm_close(d);
    free(d->audio.room);
    ps_surface_destroy(d->audio.surface);
    free(d->converter);
}
void ps_destroy(ps_drive *d)
{
    if (!d) return;
    drive_release(d);
    free(d);
}
ps_drive *ps_drive_clone(const ps_drive *src)
{
    if (!src) return NULL;
    ps_drive *copy=malloc(sizeof(*copy));
    if (!copy) return NULL;
    *copy=*src;
    /* Only the immutable profile and case tables may remain shared. */
    copy->converter=NULL;
    copy->audio.room=NULL;
    copy->audio.surface=NULL;
    copy->mfm.seagate=NULL;
    copy->mfm.mini=NULL;
    copy->scsi.board=NULL;
    copy->scsi.cheetah=NULL;
    if (src->converter) {
        copy->converter=malloc(sizeof(*copy->converter));
        if (!copy->converter) { ps_destroy(copy);return NULL; }
        *copy->converter=*src->converter;
    }
    if (!ps_mfm_copy(copy,src) || !ps_audio_copy_paths(&copy->audio,&src->audio)) {
        ps_destroy(copy);
        return NULL;
    }
    return copy;
}
int ps_drive_restore(ps_drive *d,const ps_drive *snapshot)
{
    if (!d || !snapshot || d->c.kind!=snapshot->c.kind ||
        d->output_rate!=snapshot->output_rate) return 0;
    if (d==snapshot) return 1;
    ps_drive *copy=ps_drive_clone(snapshot);
    if (!copy) return 0;
    drive_release(d);
    *d=*copy;
    free(copy);
    return 1;
}
void ps_reset(ps_drive *d)
{
    if (!d) return;
    ps_config c = d->c;
    const uint32_t output_rate=d->output_rate;
    ps_converter *converter=d->converter;
    const char *case_name=d->audio.case_name;
    struct ps_room *room=d->audio.room;
    const int has_custom_voice=d->audio.has_custom_voice;
    const ps_voice_spec custom_voice=d->audio.custom_voice;
    ps_surface_destroy(d->audio.surface);
    const uint32_t previous_controller=d->mfm_controller;
    struct mfm_fw *seagate=d->mfm.seagate;
    struct mini_fw *mini=d->mfm.mini;
    const ps_scsi scsi=d->scsi;
    const double servo_rate=d->servo_rate, hold=d->settle_hold, limit=d->acceleration_limit;
    memset(d,0,sizeof(*d));
    d->output_rate=output_rate;
    d->converter=converter;
    if (converter) {
        memset(converter->sound,0,sizeof converter->sound);
        memset(converter->load,0,sizeof converter->load);
        converter->next=0;
    }
    d->servo_rate=servo_rate;
    d->settle_hold=hold;
    d->acceleration_limit=limit;
    d->c = c;
    d->mfm.seagate=seagate;
    d->mfm.mini=mini;
    d->substeps = c.fidelity == PS_DETAILED ? 8 : 1;
    d->dt = 1.0 / c.sample_rate;
    if (c.kind<=PS_FLOPPY_525)
        d->head_alpha=-expm1(-d->dt/(c.kind==PS_FLOPPY_35 ? .00022 : .00033));
    d->winding_alpha = -expm1(-c.winding_r*d->dt/(c.winding_l*d->substeps));
    d->pickup.multiple = 1;
    d->pickup.state.speed_limit = 10000;
    d->pickup.previous_goal = c.inner_mm;
    d->drag_speed = (c.kind>=PS_CD ? 6500 : c.nominal_rpm) * PS_TAU / 60.0;
    d->nominal_drag = c.torque_constant * c.max_current *
        (c.kind == PS_HDD || c.kind == PS_ST506 ? .145 : .173);
    d->cmd.radius_mm = d->s.radius = d->step_pos =
        c.kind >= PS_MO ? c.inner_mm : c.outer_mm;
    d->audio.has_custom_voice=has_custom_voice;
    d->audio.custom_voice=custom_voice;
    const ps_voice *voice=ps_voice_get(c.profile);
    if(has_custom_voice) {
        d->quick_tray=c.kind>=PS_CD && !!custom_voice.quick_tray;
        d->slim_start=c.kind>=PS_CD && !!custom_voice.slim_start;
    } else if(c.kind>=PS_CD && voice) {
        d->quick_tray=ps_profile_is_quicktray(c.profile);
        d->slim_start=ps_profile_is_slim(c.profile);
    }
    if (c.kind>=PS_CD) ps_pickup_init(d);
    d->commutation_sector=-1;
    d->static_preload=1;
    d->self_bias=(c.kind==PS_HDD || c.kind==PS_ST506) &&
                 (has_custom_voice ? custom_voice.self_bias : voice && voice->spec.self_bias);
    d->mfm_controller=has_custom_voice ? custom_voice.mfm_controller :
                      voice ? voice->spec.mfm_controller : PS_MFM_GENERIC;
    d->index_recal=has_custom_voice ? !!custom_voice.index_recal : (voice && voice->spec.index_recal);
    d->single_hall=has_custom_voice ? !!custom_voice.single_hall : ps_single_hall(voice);
    d->brake_torque=d->index_recal ? .020 :
        c.profile == PS_PROFILE_MINISCRIBE_8425SA ? .013 : 0;
    /* Power-off topology. Do not stack a shunt on the spring brake,
     * ST-225 self-bias circuit or measured 8425SA net stopping torque.
     * Model the later dynamic-brake revision of the ST-412. */
    d->brake_limit=c.max_current;
    if ((c.kind==PS_HDD || c.kind==PS_ST506) && !d->self_bias && !d->brake_torque) {
        d->brake_ohms=.12;
        if (c.profile == PS_PROFILE_QUANTUM_BIGFOOT) {
            /* Very light electrical load. Most measured deceleration
             * is already accounted for by platter and bearing drag. */
            d->brake_ohms=112.;
        } else if (c.kind==PS_HDD && c.profile != PS_PROFILE_SEAGATE_ST3120A) {
            /* Effective return path inferred from the ST314220A shaft
             * sweep. The peak generator current recirculates locally,
             * outside the powered drive's supply current limiter. */
            d->brake_ohms=1.13;
            d->brake_limit=1.8*c.max_current;
        }
    } else if (c.kind>=PS_CD) d->brake_ohms=.65;
    else if (c.kind==PS_ZIP || c.kind==PS_MO) d->brake_ohms=.65;
    d->s.track_zero = c.kind <= PS_FLOPPY_525 || d->index_recal;
    d->s.pole_pairs = c.pole_pairs;
    d->s.bus_voltage = c.voltage;
    d->s.winding_c = 24;
    ps_loader_reset(d);
    d->rotor_offset = (double)(c.seed % 1024) * PS_TAU / 1024.0;
    if (c.balls) {
        const double q=c.ball_ratio*cos(c.contact_angle);
        d->cage_ratio=.5*(1-q);
        d->spin_ratio=.5*(1-q*q)/c.ball_ratio;
    }
    ps_audio_init(&d->audio,&c);
    d->audio.room=room;
    if (case_name) ps_set_case(d,case_name);
    if (scsi.model) {
        d->scsi=scsi;
        ps_scsi_reset(d);
    } else {
        /* A firmware image belongs to one controller, even on a voice swap. */
        if ((seagate || mini) && previous_controller!=d->mfm_controller)
            ps_mfm_close(d);
        ps_mfm_init(d);
    }
}
int ps_get_state(const ps_drive *d, ps_state *s)
{
    if (!d || !s) return 0;
    *s = d->s;
    if (d->converter) {
        uint32_t hz=d->c.sample_rate;
        s->frame=d->s.frame/hz*d->output_rate+
            ((d->s.frame%hz)*d->output_rate+d->phase_num/UINT64_C(1000000000))/hz;
    }
    return 1;
}
uint64_t ps_time_ns(const ps_drive *d)
{
    if (!d) return 0;
    uint32_t hz=d->c.sample_rate;
    return d->s.frame/hz*UINT64_C(1000000000)+
           ((d->s.frame%hz)*UINT64_C(1000000000)+d->phase_num/d->output_rate)/hz;
}
int ps_command_set(ps_drive *d, const ps_command *cmd)
{
    if (!d || !cmd || !RANGE(cmd->rpm,0,20000) ||
        !RANGE(cmd->radius_mm,d->c.inner_mm,d->c.outer_mm) ||
        cmd->gate > PS_WRITE || (cmd->faults & ~(d->c.kind >= PS_CD ? 127u : 63u))) return 0;
    ps_read_cancel(d);
    double goal = d->cmd.radius_mm;
    if (d->servo_rate && cmd->radius_mm!=goal) {
        /* Start a fresh trajectory only when the physical destination
         * changes. Repeated gates on the same track preserve settling. */
        const double tracks=fabs(cmd->radius_mm-d->s.radius)/d->c.track_pitch_mm;
        d->short_seek=ps_clip((12-tracks)/10,0,1);
        d->settle=0;
    }
    d->cmd = *cmd;
    /* A buffered controller completes its in-flight burst and accepts
     * the latest target at SEEK COMPLETE, including a request at POST. */
    if (d->c.kind < PS_CD && d->s.seek_busy && !d->index_recal && !d->mfm.spec && !d->scsi.model)
        d->cmd.radius_mm = goal;
    if (d->c.kind < PS_CD || !cmd->rpm)
        d->s.target_rpm = cmd->rpm;
    else if (!d->s.target_rpm && !d->loader.verify && d->loader.loaded && d->loader.media)
        d->s.target_rpm = d->c.nominal_rpm;
    d->s.faults = cmd->faults;
    return 1;
}
int ps_access(ps_drive *d, double pos, uint32_t gate, int motor)
{
    if (!d || !RANGE(pos,0,1)) return 0;
    const ps_config *c = &d->c;
    double a = c->inner_mm, b = c->outer_mm;
    double r = c->kind >= PS_MO ? sqrt(a*a+pos*(b*b-a*a)) : b-pos*(b-a);
    double rpm = c->kind >= PS_CD ? ps_optical_rpm(d,r) : c->nominal_rpm;
    ps_command cmd = {motor ? rpm : 0, ps_clip(r,a,b), gate, d->cmd.faults};
    return ps_command_set(d,&cmd);
}
static void tick_block(ps_drive *d, float *out, float *load, uint32_t frames)
{
    if (!d) return;
    for (uint32_t i=0; i<frames; ++i) {
        /* Once the shaft, lens and chassis have all settled the optical
         * deck is passive. Keep emulated time, temperature and carrier
         * phase advancing without integrating a million subnormal tails. */
        const int loading=d->loader.busy || d->loader.tail || d->brake_for_eject || d->queued_load;
        if (d->c.kind >= PS_CD && !loading && !(d->loader.verify && d->cmd.rpm) &&
            !d->s.target_rpm && d->s.rpm==0 &&
            d->s.read_status!=PS_READ_WAIT && d->s.read_status!=PS_READ_OUT &&
            d->s.read_status!=PS_READ_RETURN && fabs(d->s.velocity)<.001) {
            if (d->rest_frames >= d->c.sample_rate/2) {
                unsigned n=frames-i;
                if (load) memset(load+i,0,n*sizeof(*load));
                /* The acoustic tail can outlast the mechanical solver.
                 * Drain it without changing transport time or servo state. */
                unsigned drain=0;
                if (d->audio.room && d->rest_frames<2*d->c.sample_rate) {
                    drain=2*d->c.sample_rate-d->rest_frames;
                    if (drain>n) drain=n;
                    for (unsigned j=0;j<drain;j++) {
                        const float y=(float)ps_room_tick(d->audio.room,0,0);
                        if (out) out[i+j]=y;
                    }
                    d->rest_frames+=drain;
                }
                if (out && drain<n) memset(out+i+drain,0,(n-drain)*sizeof(*out));
                d->s.frame+=n;
                d->s.winding_c=24+(d->s.winding_c-24)*exp(-.02*n*d->dt);
                d->ripple+=22000.0*n*d->dt;
                d->ripple-=floor(d->ripple);
                return;
            }
            ++d->rest_frames;
        } else d->rest_frames=0;
        const double phase=d->s.phase;
        double kick=loading ? ps_loading_tick(d,0) : 0;
        ps_servo_tick(d);
        ps_motor_tick(d);
        if (d->s.read_status>=PS_READ_WAIT && d->s.read_status<=PS_READ_RETURN)
            ps_read_tick(d,phase);
        const double ia=d->head.phase_a, ib=d->head.phase_b;
        float y = d->audio.muted ? 0 : ps_audio_tick(&d->audio,&d->c,&d->s,ia*ia+ib*ib,
                                loading ? d->loader.sound : 0,kick);
        if (out) out[i] = y;
        if (load) load[i]=d->audio.mount_load;
        ++d->s.frame;
    }
}
static void tick_private(ps_drive *d, float *out, uint32_t frames)
{
    if (!d || !d->audio.surface) {
        tick_block(d,out,NULL,frames);
        return;
    }
    while (frames) {
        float load[256];
        unsigned n=frames>256 ? 256 : frames;
        tick_block(d,out,load,n);
        ps_surface_add(d->audio.surface,out,load,n);
        if (out) out+=n;
        frames-=n;
    }
}

static void converter_push(ps_drive *d,int private_surface)
{
    ps_converter *v=d->converter;
    unsigned j=v->next;
    tick_block(d,v->sound+j,v->load+j,1);
    if (private_surface && d->audio.surface)
        ps_surface_add(d->audio.surface,v->sound+j,v->load+j,1);
    v->next=(j+1)%PS_SRC_TAPS;
}

static void render_converted(ps_drive *d,float *out,float *load,uint32_t frames,int private_surface)
{
    const uint64_t period=(uint64_t)d->output_rate*UINT64_C(1000000000);
    ps_converter *v=d->converter;
    for (uint32_t j=0; j<frames; ++j) {
        d->phase_num+=PS_DRIVE_HZ*UINT64_C(1000000000);
        while (d->phase_num>=period) {
            d->phase_num-=period;
            converter_push(d,private_surface);
        }
        if (!out&&!load) continue;
        unsigned phase=(unsigned)(d->phase_num*PS_SRC_PHASES/period);
        double y=0,force=0;
        for (unsigned i=0;i<PS_SRC_TAPS;i++) {
            unsigned k=(v->next+PS_SRC_TAPS-1-i)%PS_SRC_TAPS;
            double a=v->coeff[phase][i];
            y+=v->sound[k]*a;
            force+=v->load[k]*a;
        }
        if (out) out[j]=(float)y;
        if (load) load[j]=(float)force;
    }
}
void ps_render_load(ps_drive *d,float *out,float *load,uint32_t frames)
{
    if (d&&d->converter) render_converted(d,out,load,frames,0);
    else tick_block(d,out,load,frames);
}
void ps_render(ps_drive *d,float *out,uint32_t frames)
{
    if (d&&d->converter) render_converted(d,out,NULL,frames,1);
    else tick_private(d,out,frames);
}
int ps_advance_ns(ps_drive *d,uint32_t ns)
{
    if (!d || d->c.kind!=PS_ST506) return 0;
    /* Integer common denominator accepts arbitrary mixtures of host time
     * and requested audio frames. No repeated microsecond rounding. */
    uint64_t ticks=(uint64_t)ns*PS_DRIVE_HZ;
    uint64_t period=(uint64_t)d->output_rate*UINT64_C(1000000000);
    d->phase_num+=(ticks%UINT64_C(1000000000))*d->output_rate;
    uint32_t steps=(uint32_t)(ticks/UINT64_C(1000000000)+d->phase_num/period);
    d->phase_num%=period;
    if (d->converter) {
        for (uint32_t i=0;i<steps;i++) converter_push(d,1);
    } else tick_private(d,NULL,steps);
    return 1;
}
