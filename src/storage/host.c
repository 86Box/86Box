/* SPDX-License-Identifier: GPL-2.0-or-later
 * Host adapter only. No synthesis, physical coefficients or UI here.
 * The emulator calls the hooks and sound_source on the same thread.
 */
#include <86box/storage_physics.h>
#include <86box/snd_speaker.h>
#include <86box/86box.h>
#include <86box/thread.h>
#include "physical/physical_storage.h"
#include "physical/ps_floppy_flux.h"
#include "physical/ps_optical_signal.h"
extern ps_86o *cdrom_image_optics(unsigned id);
#include "physical/physical_media.h"
#include "physical/physical_st412.h"
#include <math.h>
#include <stdatomic.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <86box/plat.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/hdd.h>
#include <86box/device.h>
#include <86box/hwm.h>
#include <86box/cpu_events.h>
#include "thermal.h"
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/machine.h>
#include <86box/video.h>

enum { RATE = 48000, BLOCK = 960, FDD_COUNT = 8, HDD_COUNT = HDD_NUM, CD_COUNT = MEDIA_MAX_DRIVES };
typedef struct {
    ps_drive *drive;
    ps_config config;
    uint32_t idle, generation;
    unsigned rendered, bus_kind, last_controller, toc_tracks;
    double position;
    int running, muted, floppy_rpm, loading_known;
    unsigned last_lines;
} drive_slot;
static drive_slot slots[FDD_COUNT + HDD_COUNT + CD_COUNT];
/* The FDC only sees completed blocks, never a worker-owned drive.
 * The bit clock can tick millions of times per second. It must not
 * synchronize the worker or advance the mechanical solver per cell. */
static ps_floppy_flux floppy_flux[FDD_COUNT];
static unsigned floppy_starting[FDD_COUNT];
static const char *profiles[FDD_COUNT + HDD_COUNT + CD_COUNT];
static const char *scsi_models[HDD_COUNT];
static int scsi_stopped[HDD_COUNT];
static int scsi_wait;
static int trace, detailed;
static int flux_mode;
/* The block backend runs on the emulation thread. The sound worker
 * never reads the magnetic cache. */
static ps_medium *media[HDD_COUNT];
static ps_port *ports[HDD_COUNT];
static int faults[HDD_COUNT],track_mode,blank_media;
static unsigned corrected[HDD_COUNT];
void hdd_image_track_long(uint8_t id,uint8_t *check,int write){
    if(id<HDD_COUNT&&ports[id])ps_port_long(ports[id],check,write);
}
int hdd_image_track_corrected(uint8_t id){return id<HDD_COUNT?corrected[id]:0;}
void hdd_image_track_attempt(uint8_t id,unsigned attempt){
    if(id<HDD_COUNT)ps_port_attempt(ports[id],attempt);
}
int hdd_image_track_bad_id(uint8_t id){
    return id<HDD_COUNT&&ps_port_bad_id(ports[id]);
}
extern int hdd_image_track_mirror(void *,uint32_t,unsigned,const uint8_t *);
static int legacy_track(void *user,uint32_t first,unsigned count,uint8_t *data)
{
    return hdd_image_read_backend((int)(uintptr_t)user,first,count,data)==0;
}
int storage_track_mode(void){return track_mode;}
int storage_track_attached(unsigned id){return id<HDD_COUNT&&ports[id]!=NULL;}
int storage_track_fault(unsigned id){return id<HDD_COUNT&&faults[id]?faults[id]:0x80;}
void storage_track_controller(unsigned id,int cylinder)
{
    if(storage_track_attached(id))ps_port_controller(ports[id],cylinder,0);
}
void storage_physics_unmount(unsigned id)
{
    if(id>=HDD_COUNT)return;
    ps_port_close(ports[id]);ports[id]=NULL;faults[id]=0;
    ps_media_destroy(media[id]);
    media[id]=NULL;
}
unsigned storage_case;
static const char *active_case;

const char *storage_case_name(unsigned index)
{
    return ps_case_name(index);
}

void storage_case_load(const char *name)
{
    storage_case=0;
    for (unsigned i=0; name && ps_case_name(i); ++i)
        if (!strcmp(ps_case_name(i),name)) { storage_case=i; break; }
}
static const int *clock_pos, *timeline;
static int render_frame;
static void synchronize(void);
static void start_worker(void);
static void stop_worker(void);

/* The emulation thread requests a generation when the optical mechanism
 * has to acquire a new speed or move to a non-contiguous transfer. The
 * worker publishes completion at a block boundary. Sequential sectors
 * in a stream do not incur a full audio block of latency per sector. */
typedef struct optical_request {
    uint32_t lba, generation, published;
    int speed, read_speed;
    unsigned gate;
    uint64_t last, since;
} optical_request;
static optical_request requests[CD_COUNT];
static uint64_t tray_deadline[CD_COUNT];
static uint64_t elapsed;

static void publish_optical(void)
{
    for (unsigned i=0;i<CD_COUNT;++i) {
        const drive_slot *slot=&slots[FDD_COUNT+HDD_COUNT+i];
        optical_request *r=&requests[i];
        if (!slot->drive || !slot->generation || slot->generation!=r->generation) continue;
        const int pending=r->published!=slot->generation;
        if (!pending && (!r->read_speed || r->read_speed>=r->speed)) continue;
        ps_state state;
        ps_get_state(slot->drive,&state);
        if (r->gate==PS_READ && !cdrom_image_optics(i)) {
            /* The first plateau verifies the lead-in at 1x. Sector images
             * can stream once that succeeds, while the spindle continues
             * accelerating. Leave the motor target at the requested speed. */
            ps_optical_state o;
            if (!ps_get_optical(slot->drive,&o) || o.speed_stage<2 ||
                !o.focus_locked || !o.tracking_locked) continue;
            /* Map spindle progress onto the controller's configured rate.
             * High-speed CAV profiles cap RPM below nominal_rpm * speed.
             * A later seek need not repeat a completed spin-up. */
            const double base=slot->config.nominal_rpm;
            const double goal=fmin(o.requested_rpm,o.speed_limit);
            int speed=r->speed;
            if (!state.locked && r->read_speed<r->speed && goal>base) {
                double progress=(state.rpm-base)/(goal-base);
                speed=1+(int)((r->speed-1)*fmin(1.0,fmax(0.0,progress)));
            }
            if (trace && speed!=r->read_speed)
                always_log("Storage optical %u transfer %dx at %.3f rpm\n",i,speed,state.rpm);
            r->read_speed=speed;
        } else if (!state.locked || ps_optical_pending(slot->drive)) continue;
        if (!pending) continue;
        r->published=slot->generation;
        if (trace) always_log("Storage optical %u ready at %.3f rpm, elapsed %.3f s\n",
                              i,state.rpm,(double)(elapsed-requests[i].since)/RATE);
    }
}

static void publish_floppy_flux(void)
{
    if (!flux_mode) return;
    for (unsigned i=0;i<FDD_COUNT;i++) {
        if (!ps_floppy_flux_update(&floppy_flux[i],slots[i].drive,flux_mode==2))
            floppy_flux[i].period_scale=0;
    }
}

int storage_physics_fdd_flux(unsigned id, ps_floppy_flux *out)
{
    if (!timeline || !flux_mode || id>=FDD_COUNT || !out) return 0;
    *out=floppy_flux[id];
    /* No completed block yet after MOTOR ON. Poll slowly until the
     * first speed estimate rather than assuming nominal RPM. */
    if (!out->period_scale) {
        if (!floppy_starting[id]) return 0;
        *out=(ps_floppy_flux){.period_scale=40};
    }
    return 1;
}

int storage_physics_optical_read_speed(unsigned id, int requested)
{
    if (!timeline || id>=CD_COUNT || requested<=1 || cdrom_image_optics(id)) return requested;
    const optical_request *r=&requests[id];
    if (r->gate!=PS_READ) return requested;
    if (!r->read_speed) return 1;
    return r->read_speed<requested ? r->read_speed : requested;
}

int storage_physics_optical_busy(unsigned id)
{
    if (!timeline || id>=CD_COUNT) return 0;
    const optical_request *r=&requests[id];
    if (r->gate!=PS_READ || r->generation==r->published) return 0;
    /* Signal images need full channel lock. For sector images bound
     * initial acquisition so a stalled motor cannot time out the BIOS. */
    if (cdrom_image_optics(id)) return elapsed-r->since < RATE*12;
    return !r->read_speed && elapsed-r->since < RATE*2;
}

/* The strings are from the fixed drive profile tables. A user-specified
 * mechanism runs at its own rated speed, independent of the guest bus. */
void storage_physics_select(unsigned id, int hard_disk, const char *name)
{
    synchronize();
    if (hard_disk && id<HDD_COUNT) scsi_models[id]=NULL;
    if (id < (hard_disk ? HDD_COUNT : FDD_COUNT))
        profiles[(hard_disk ? FDD_COUNT : 0) + id] = name;
}
void storage_physics_scsi_select(unsigned id,const char *preset)
{
    synchronize();
    if (id<HDD_COUNT) scsi_models[id]=preset ? preset : "";
}
static float mix[BLOCK];
static float mount_load[BLOCK];
static ps_surface *desk;
static ps_fans *fans, *powered_fans;
static atomic_int fan_tach[PS_FAN_COUNT];
static unsigned coast_frames;
static int power_cut, coast_drain;

/* Socketed 386 upgrades and later desktop coolers. Use the actual
 * installed package, not the board's list of possible upgrades. */
int storage_cpu_fan_supported(uint32_t package)
{
    return !!(package & (CPU_PKG_386DX | CPU_PKG_386DX_DESKPRO386 | CPU_PKG_486DLC |
                         CPU_PKG_486BL | CPU_PKG_SOCKET1 | CPU_PKG_SOCKET3 |
                         CPU_PKG_SOCKET3_PC330 | CPU_PKG_SOCKET4 | CPU_PKG_SOCKET5_7 |
                         CPU_PKG_SOCKET8 | CPU_PKG_SLOT1 | CPU_PKG_SLOT2 | CPU_PKG_SOCKET370));
}

int storage_fan_rpm(unsigned role)
{
    return role < PS_FAN_COUNT ? atomic_load_explicit(&fan_tach[role], memory_order_relaxed) : 0;
}

static void publish_rpm(const ps_cooling *state)
{
    for (unsigned i=0; i<PS_FAN_COUNT; ++i)
        atomic_store_explicit(&fan_tach[i], state ? state->rpm[i] : 0, memory_order_relaxed);
}
static int controlled, cpu_control;
static uint32_t fan_frames, last_idle;
static thermal_activity activity;
static ps_heat heat;

void storage_physics_sample_cpu(uint32_t address)
{
    if (controlled && !power_cut) thermal_sample(&activity,address);
}

/* Resolve board and adapter identities once, after machine_init. */
static float chipset_heat(void)
{
    switch (machine_get_chipset(machine)) {
        case MACHINE_CHIPSET_INTEL_440BX: case MACHINE_CHIPSET_INTEL_440GX:
        case MACHINE_CHIPSET_INTEL_440LX: case MACHINE_CHIPSET_INTEL_440ZX: return 7.f;
        case MACHINE_CHIPSET_INTEL_430FX: case MACHINE_CHIPSET_INTEL_430HX:
        case MACHINE_CHIPSET_INTEL_430VX: case MACHINE_CHIPSET_INTEL_430TX: return 4.5f;
        case MACHINE_CHIPSET_ALI_ALADDIN_IV_PLUS: case MACHINE_CHIPSET_ALI_ALADDIN_V: return 5.f;
        default: break;
    }
    const int type = machine_get_type(machine);
    return type <= MACHINE_TYPE_286 ? 2.f : type <= MACHINE_TYPE_SOCKET3_4 ? 3.f :
           type < MACHINE_TYPE_SOCKET8 ? 5.f : 7.f;
}

static float graphics_heat(void)
{
    float watts = 0.f;
    for (unsigned i=0; i<GFXCARD_MAX; ++i) {
        const int card=gfxcard[i];
        if (card <= VID_NONE) continue;
        if (card == VID_INTERNAL) {
            watts += 1.5f;
            continue;
        }
        const char *id=video_get_internal_name(card);
        if (!id) continue;
        if (strstr(id,"voodoo") || strstr(id,"banshee") || strstr(id,"tnt")) watts += 12.f;
        else if (strstr(id,"virge") || strstr(id,"riva") || strstr(id,"v1000") ||
                 strstr(id,"v2x00") || strstr(id,"rage")) watts += 7.f;
        else if (strstr(id,"mda") || strstr(id,"cga") || strstr(id,"hercules")) watts += 1.5f;
        else watts += 3.f;
    }
    if (voodoo_enabled)
        watts += config_get_int(voodoo_device.name,"sli",0) ? 20.f : 10.f;
    return watts;
}

static float disk_heat(void)
{
    float watts = 0.f;
    for (unsigned i=0; i<HDD_COUNT; ++i) {
        const drive_slot *slot = &slots[FDD_COUNT+i];
        if (!slot->drive) continue;
        if (!slot->running) {
            watts += .8f;
            continue;
        }
        const float rpm = slot->config.nominal_rpm;
        watts += slot->bus_kind == PS_ST506 ? 12.f : 2.f + .00065f * rpm;
        if (slot->idle) watts += 2.f; /* recent head activity */
    }
    return watts;
}

_Static_assert((int)PS_FAN_CPU == (int)HWM_FAN_CPU && (int)PS_FAN_PSU == (int)HWM_FAN_PSU &&
               (int)PS_FAN_CASE == (int)HWM_FAN_CASE, "Fan roles must match HWM channels");

/* Called on the emulation thread after the preceding mixer block has
 * completed. No worker accesses guest registers or CPU state. */
static void update_cooling(unsigned frames)
{
    fan_frames += frames;
    if (fan_frames < RATE / 10) return;
    const uint32_t idle = cpu_events.hlt_cycles - last_idle;
    last_idle = cpu_events.hlt_cycles;
    const float dt = (float)fan_frames / RATE;
    fan_frames = 0;
    const float cycles_in_window = cpu_s ? cpu_s->rspeed * dt : 0.f;
    const float load = thermal_load(&activity, idle, cycles_in_window);
    if (!heat.chipset) {
        heat.chipset = chipset_heat();
        heat.graphics = graphics_heat();
    }
    if (cpu_s) {
        const thermal_point point = thermal_cpu(cpu_s, hwm_get_vcore());
        heat.cpu_idle = point.idle;
        heat.cpu_active = point.active;
    }
    heat.disks = disk_heat();

    ps_cooling sample;
    ps_fans_sample(fans,&sample);
    publish_rpm(&sample);
    uint8_t duty[PS_FAN_COUNT] = {0};
    /* Signed, whole-degree temperature sensors saturate on fan failure. */
    const uint8_t cpu_c = sample.cpu_c >= 127.f ? 127 : (uint8_t)(sample.cpu_c + .5f);
    unsigned manual = hwm_fan_update(sample.enabled,cpu_c,sample.rpm,duty);
    manual &= (1u << PS_FAN_CPU) | (1u << PS_FAN_CASE);
    if (cpu_control == FAN_THERMISTOR)
        manual &= ~(1u << PS_FAN_CPU);
    if (cpu_control == FAN_FIXED || (cpu_control == FAN_MOTHERBOARD && !(manual & (1u << PS_FAN_CPU)))) {
        manual |= 1u << PS_FAN_CPU;
        duty[PS_FAN_CPU] = 255;
    }
    ps_fans_control_heat(fans,dt,load,manual,duty,&heat);
    if (trace)
        always_log("Cooling load %.3f CPU %.2f C case %.2f C rpm %u/%u/%u duty %u/%u/%u manual %u W idle/active %.2f/%.2f chipset/GPU/HDD %.2f/%.2f/%.2f\n",
                   load,sample.cpu_c,sample.case_c,sample.rpm[0],sample.rpm[1],sample.rpm[2],
                   sample.duty[0],sample.duty[1],sample.duty[2],manual,heat.cpu_idle,heat.cpu_active,
                   heat.chipset,heat.graphics,heat.disks);
}
static void *speaker_source;
static int32_t speaker_block[2*BLOCK];

void storage_physics_mount_speaker(void *source)
{
    if (desk && speaker_mount_case(source)) {
        ps_surface_speaker_mount(desk,speaker_profile_name(speaker_profile));
        speaker_source=source;
    }
    if (trace && speaker_source) always_log("Storage PC speaker mounted on case\n");
}

/* A board reset drops controller and image handles, not spindle power.
 * Keep only the mechanical object between sound_close and hdd_audio_reset.
 * The identity was captured at attachment, before Settings could edit it. */
static void advance(drive_slot *slot, unsigned end);
static struct powered_hdd {
    char *path;
    unsigned bus, preset, profile, rpm, enclosure;
    drive_slot saved;
} powered[HDD_COUNT];

static drive_slot coasting_media[FDD_COUNT + CD_COUNT];
static int restart_fans;

static int spinning(const drive_slot *slot)
{
    ps_state state;
    return slot->drive && ps_get_state(slot->drive,&state) && state.rpm > 1.;
}

void storage_physics_restart_fans_on_reset(void)
{
    restart_fans = 1;
}

void storage_physics_preserve_motors(void)
{
    const int hardware_change = restart_fans;
    restart_fans = 0;
    if (!timeline) return;
    /* During power-off the coast mixer owns time. The frozen guest clock
     * must not advance a second partial block when the power returns. */
    if (!power_cut) synchronize();
    stop_worker();
    if (power_cut && (coast_drain || coast_frames >= 30*RATE)) return;
    ps_cooling state = {0};
    if (power_cut && fans) ps_fans_sample(fans,&state);
    if (!hardware_change && (!power_cut || state.rpm[0] || state.rpm[1] || state.rpm[2])) {
        powered_fans = fans;
        fans = NULL;
    } else if (trace && fans && hardware_change)
        always_log("Cooling restart after hardware change\n");
    if (power_cut && !hardware_change) {
        /* Removable mechanisms coast until the new controller asserts its
         * motor line. Discard old read requests and their completion IDs. */
        for (unsigned i=0;i<FDD_COUNT+CD_COUNT;i++) {
            drive_slot *slot=&slots[i<FDD_COUNT ? i : i+HDD_COUNT];
            if (!spinning(slot)) continue;
            if (i>=FDD_COUNT) ps_optical_observe(slot->drive,NULL);
            slot->generation=slot->rendered=0;
            slot->floppy_rpm=0;
            coasting_media[i]=*slot;
            slot->drive=NULL;
        }
    }
    for (unsigned i=0;i<HDD_COUNT;i++) {
        drive_slot *slot=&slots[FDD_COUNT+i];
        if (!powered[i].path || !slot->drive) continue;
        if (power_cut ? !spinning(slot) : !slot->running) continue;
        if (!power_cut) advance(slot,(unsigned)render_frame);
        powered[i].saved=*slot;
        slot->drive=NULL;
    }
}

void storage_physics_bind_hdd(unsigned id, const char *path, unsigned bus, unsigned preset,
                              unsigned profile, unsigned rpm)
{
    if (!timeline || id>=HDD_COUNT) return;
    synchronize();
    struct powered_hdd *p=&powered[id];
    drive_slot *slot=&slots[FDD_COUNT+id];
    if (p->saved.drive && !slot->drive && p->bus==bus && p->preset==preset &&
        p->profile==profile && p->rpm==rpm && p->enclosure==storage_case && !strcmp(p->path,path)) {
        *slot=p->saved;
        p->saved.drive=NULL;
        slot->rendered=slot->idle=0;
        slot->running=1;
        ps_access(slot->drive,slot->position,PS_IDLE,1);
        if (trace) {
            ps_state state;
            ps_get_state(slot->drive,&state);
            always_log("Storage HDD %u resumed at %.3f rpm after reset\n",id,state.rpm);
        }
        return;
    }
    ps_destroy(p->saved.drive);
    free(p->path);
    *p=(struct powered_hdd){.path=strdup(path),.bus=bus,.preset=preset,.profile=profile,
                            .rpm=rpm,.enclosure=storage_case};
    storage_physics_hdd(id,bus==HDD_BUS_MFM,rpm,0,0);
}

void storage_physics_release_hdds(void)
{
    for (unsigned i=0;i<HDD_COUNT;i++) {
        if (!powered[i].saved.drive) continue;
        ps_destroy(powered[i].saved.drive);
        free(powered[i].path);
        powered[i]=(struct powered_hdd){0};
    }
}

void storage_physics_close(void)
{
    stop_worker();
    if (controlled) {
        uint16_t rpm[PS_FAN_COUNT] = {0};
        uint8_t duty[PS_FAN_COUNT] = {0};
        hwm_fan_update(0,0,rpm,duty);
        controlled = 0;
    }
    ps_fans_destroy(fans);
    fans=NULL;
    publish_rpm(NULL);
    power_cut=coast_drain=0;
    coast_frames=0;
    for(unsigned i=0;i<HDD_COUNT;i++) {
        storage_physics_unmount(i);
        if (!powered[i].saved.drive) {
            free(powered[i].path);
            powered[i].path=NULL;
        }
    }
    ps_surface_destroy(desk);
    desk=NULL;
    speaker_source=NULL;
    memset(mount_load,0,sizeof(mount_load));
    timeline = clock_pos = NULL;
    for (unsigned i = 0; i < sizeof(slots)/sizeof(slots[0]); ++i)
        ps_destroy(slots[i].drive);
    elapsed=0;
    memset(requests,0,sizeof(requests));
    memset(tray_deadline,0,sizeof(tray_deadline));
    memset(slots, 0, sizeof(slots));
    memset(floppy_flux,0,sizeof(floppy_flux));
    memset(floppy_starting,0,sizeof(floppy_starting));
    memset(profiles, 0, sizeof(profiles));
    memset(scsi_models,0,sizeof(scsi_models));
    memset(scsi_stopped,0,sizeof(scsi_stopped));
    memset(mix, 0, sizeof(mix));
}
void storage_physics_start(const int *clock)
{
    storage_physics_close();
    if (ps_version() == PS_ABI_VERSION) { timeline=clock; clock_pos=&render_frame; }
    else always_log("Storage DLL ABI mismatch, mechanical audio disabled.\n");
    trace = getenv("86BOX_STORAGE_TRACE") != NULL;
    const char *wait=getenv("86BOX_STORAGE_SCSI_READY");
    scsi_wait=wait && !strcmp(wait,"1");
#ifdef STORAGE_DETAILED
    detailed = 1;
#else
    detailed = 0;
#endif
    const char *mode = getenv("86BOX_STORAGE_MODE");
    if (mode && !strcmp(mode,"detailed")) detailed = 1;
    if (mode && !strcmp(mode,"realtime")) detailed = 0;
    const char *flux=getenv("86BOX_STORAGE_FLUX");
    flux_mode=flux && !strcmp(flux,"off") ? 0 : flux && !strcmp(flux,"detailed") ? 2 : 1;
    track_mode=flux&&(!strcmp(flux,"tracks")||!strcmp(flux,"tracks-detailed"));
    if(track_mode&&!strcmp(flux,"tracks-detailed"))flux_mode=2;
    const char *blank=getenv("86BOX_STORAGE_BLANK");
    blank_media=blank&&!strcmp(blank,"1");
    active_case=ps_case_name(storage_case);
    if (timeline) {
        desk=ps_surface_create(RATE,active_case);
        const int cpu_rpm = cpu_f && storage_cpu_fan_supported(cpu_f->package) ? fan_cpu_rpm : 0;
        if (cpu_rpm || fan_psu_rpm || fan_case_rpm)
            fans=ps_fans_create_models(RATE,active_case,cpu_rpm,fan_psu_rpm,fan_case_rpm,fan_models);
    }
    for (unsigned i=0;i<FDD_COUNT+CD_COUNT;i++) {
        drive_slot *saved=&coasting_media[i];
        if (!saved->drive) continue;
        if (timeline) {
            slots[i<FDD_COUNT ? i : i+HDD_COUNT]=*saved;
            if (trace) {
                ps_state state;
                ps_get_state(saved->drive,&state);
                always_log("Storage %s %u coasting at %.3f rpm after power-on\n",
                           i<FDD_COUNT ? "FDD" : "optical", i<FDD_COUNT ? i : i-FDD_COUNT,state.rpm);
            }
        } else ps_destroy(saved->drive);
        *saved=(drive_slot){0};
    }
    if (powered_fans) {
        ps_fans_resume(fans, powered_fans);
        ps_fans_destroy(powered_fans);
        powered_fans = NULL;
        if (fans) {
            ps_cooling state;
            ps_fans_sample(fans, &state);
            publish_rpm(&state);
            if (trace)
                always_log("Cooling resumed CPU %.2f C rpm %u/%u/%u after reset\n",
                           state.cpu_c, state.rpm[0], state.rpm[1], state.rpm[2]);
        }
    }
    controlled = fans != NULL;
    heat = (ps_heat){0};
    activity = (thermal_activity){0};
    cpu_control = fan_control;
    fan_frames = 0;
    last_idle = cpu_events.hlt_cycles;
    if (trace) always_log("Storage case %s\n",active_case);
    start_worker();
}
static void advance(drive_slot *slot, unsigned end)
{
    float buf[BLOCK], load[BLOCK];
    if (!slot->drive || end > BLOCK) return;
    while (slot->rendered < end) {
        unsigned n = end - slot->rendered;
        if (slot->idle && n > slot->idle) n = slot->idle;
        if (desk) ps_render_load(slot->drive,buf,load,n);
        else ps_render(slot->drive, buf, n);
        ps_scsi_state controller;
        if (trace && ps_get_scsi(slot->drive,&controller)) {
            unsigned signals=ps_scsi_signals(slot->drive);
            unsigned status=1+controller.phase+8*controller.overlay+16*signals+128*controller.fault;
            if (status!=slot->last_controller) {
                always_log("Storage SCSI %s phase %u ROM %u PC %04x overlay %u pulses %u fault %u signals %u\n",
                           scsi_models[(slot-slots)-FDD_COUNT],controller.phase,controller.firmware,
                           controller.pc,controller.overlay,controller.pulses,controller.fault,signals);
                slot->last_controller=status;
            }
        } else if (trace && slot->config.kind == PS_ST506) {
            ps_mfm_state m;
            if (ps_get_mfm(slot->drive,&m)) {
                unsigned status = 1 + m.source + 4*m.ready + 8*m.seek_complete;
                if (status != slot->last_controller) {
                    always_log("Storage MFM %s source %u ready %u complete %u cylinder %u PC %04x ROM steps %u\n",
                               ps_profile_name(slot->config.profile),m.source,m.ready,m.seek_complete,
                               m.cylinder,m.pc,m.rom_steps);
                    slot->last_controller = status;
                }
            }
        }
        if (!slot->muted)
            for (unsigned i = 0; i < n; ++i) {
                mix[slot->rendered+i] += buf[i];
                if (desk) mount_load[slot->rendered+i] += load[i];
            }
        slot->rendered += n;
        if (slot->idle && !(slot->idle -= n)) {
            if (slot->config.kind >= PS_CD) slot->running = 0;
            if (slot->config.kind <= PS_FLOPPY_525) {
                /* A gate timeout releases the head. Only the motor
                 * line and density select control spindle speed. */
                const ps_config *c = &slot->config;
                const double r = c->outer_mm - slot->position*(c->outer_mm-c->inner_mm);
                const ps_command idle = {slot->floppy_rpm,r,PS_IDLE,0};
                ps_command_set(slot->drive,&idle);
            } else ps_access(slot->drive, slot->position, PS_IDLE, slot->running);
        }
    }
}
static int scsi_rom(const char *file,uint8_t *data,size_t size)
{
    const char *folder=getenv("86BOX_STORAGE_ROMS");
    char path[4096];
    int custom=folder && *folder;
    int n=snprintf(path,sizeof(path),"%s/%s",custom ? folder : "roms/hdd/scsi",file);
    if (n<0 || (size_t)n>=sizeof(path)) return 0;
    FILE *f=custom ? plat_fopen(path,"rb") : rom_fopen(path,"rb");
    if (!f) return 0;
    int ok=fread(data,1,size,f)==size && fgetc(f)==EOF && !ferror(f);
    fclose(f);
    return ok;
}

static void attach_drive_rom(ps_drive *drive,unsigned kind)
{
    uint32_t size;
    const char *file=ps_scsi_load_file(drive,&size);
    if (file) {
        uint8_t *data=malloc(size);
        int ok=data && scsi_rom(file,data,size) && ps_scsi_load(drive,data,size,NULL,0);
        free(data);
        if (trace) always_log("Storage 18LP %s %s\n",file,ok ? "C166 loaded" : "using timing model");
        return;
    }
    if (kind!=PS_ST506) return;
    ps_scsi_state state;
    if (ps_get_scsi(drive,&state)) {
        uint8_t rom[4096],overlay[8192];
        int ok=scsi_rom("st-225n_80022-501.bin",rom,sizeof(rom)) &&
               scsi_rom("firmware_track_marker_7.bin",overlay,sizeof(overlay)) &&
               ps_scsi_load(drive,rom,sizeof(rom),overlay,sizeof(overlay));
        if (trace) always_log("Storage ST225N %s\n",ok ? "8051 ROM and service track loaded" : "using timing model");
        return;
    }
    const char *name = ps_mfm_rom_name(drive);
    if (!name) return;
    const char *folder = getenv("86BOX_STORAGE_ROMS");
    char path[4096];
    FILE *f = NULL;
    if (folder && *folder) {
        int n = snprintf(path, sizeof(path), "%s/%s", folder, name);
        if (n >= 0 && (size_t) n < sizeof(path))
            f = plat_fopen(path, "rb");
    } else {
        /* Use every configured 86Box ROM root, including the VM's ROMs. */
        int n = snprintf(path, sizeof(path), "roms/hdd/st506/%s", name);
        if (n >= 0 && (size_t) n < sizeof(path))
            f = rom_fopen(path, "rb");
    }
    int loaded = 0;
    if (f) {
        uint8_t bytes[4097];
        size_t count = fread(bytes,1,sizeof(bytes),f);
        if (!ferror(f)) loaded = ps_mfm_load(drive,bytes,(uint32_t)count);
        fclose(f);
    }
    if (trace) always_log("Storage controller %s %s\n",name,loaded ? "loaded" : "using timing model");
}
static drive_slot *get_slot(unsigned index, unsigned kind, unsigned rpm, int tracks)
{
    if (!clock_pos || *clock_pos < 0 || *clock_pos > BLOCK) return NULL;
    drive_slot *slot = &slots[index];
    advance(slot, (unsigned)*clock_pos);
    if (!slot->drive || slot->bus_kind != kind) {
        if(index>=FDD_COUNT && index<FDD_COUNT+HDD_COUNT)
            storage_physics_unmount(index-FDD_COUNT);
        ps_destroy(slot->drive);
        memset(slot, 0, sizeof(*slot));
        slot->rendered = (unsigned)*clock_pos;
        slot->bus_kind = kind;
        ps_defaults(&slot->config, kind, RATE);
        const int floppy = index<FDD_COUNT;
        const int hdd = !floppy && index<FDD_COUNT+HDD_COUNT;
        char key[64];
        snprintf(key,sizeof(key),"86BOX_STORAGE_%s%u",floppy?"FDD":hdd?"HDD":"CD",
                 floppy ? index : hdd ? index-FDD_COUNT : index-FDD_COUNT-HDD_COUNT);
        const char *name = getenv(key);
        if (!name || !*name) name = profiles[index];
        if (name && !strcmp(name,"mute")) {
            slot->muted = 1;
            name = NULL;
        }
        if (name && (!strcmp(name,"auto") || !strcmp(name,"none"))) name = NULL;
        if (name && (kind==PS_CD || kind==PS_DVD)) {
            if (!strcmp(name,"quicktray")) name=kind==PS_CD ? "cd-quicktray" : "dvd-quicktray";
            else if (!strcmp(name,"slim")) name=kind==PS_CD ? "cd-slim" : "dvd-slim";
        }
        if (!name && kind==PS_FLOPPY_35) name="epson-sd800";
        if (!name && kind==PS_FLOPPY_525 && tracks>50) name="epson-sd700";
        ps_config tuned;
        if (name && ps_profile_config(&tuned,name,RATE) &&
            (tuned.kind==kind || (hdd && (tuned.kind==PS_HDD || tuned.kind==PS_ST506))))
            slot->config = tuned;
        char wind_key[72];
        snprintf(wind_key,sizeof(wind_key),"%s_WIND",key);
        const char *wind=getenv(wind_key);
        if (wind && *wind) {
            char *end;
            const double level=strtod(wind,&end);
            if (!*end && level>=0 && level<=4) slot->config.wind_gain=level;
        }
        slot->config.seed += index * 7919u;
        slot->config.fidelity = detailed ? PS_DETAILED : PS_REALTIME;
        if ((!hdd || !slot->config.profile) && rpm >= 60 && rpm <= 18000) slot->config.nominal_rpm = rpm;
        if (tracks > 0) {
            if (kind == PS_FLOPPY_525) slot->config.track_pitch_mm = 25.4/(tracks>50 ? 96 : 48);
            slot->config.inner_mm = slot->config.outer_mm - tracks*slot->config.track_pitch_mm;
        }
        const char *scsi=hdd && !slot->config.profile ? scsi_models[index-FDD_COUNT] : NULL;
        slot->drive=scsi ? ps_scsi_create(&slot->config,scsi) : ps_create(&slot->config);
        if (slot->drive) ps_set_case(slot->drive,active_case);
        if (slot->drive && hdd) {
            ps_mfm_state m;
            attach_drive_rom(slot->drive,slot->config.kind);
            /* The last data cylinder approximates the inner landing zone. */
            if (ps_get_mfm(slot->drive,&m)) ps_mfm_rest(slot->drive,m.cylinders-1);
        }
        if (trace) always_log("Storage %s %s %.0f rpm %s\n",key,
            slot->config.profile ? ps_profile_name(slot->config.profile) : "generic",
            slot->config.nominal_rpm, detailed ? "detailed" : "realtime");
    }
    return slot->drive ? slot : NULL;
}
static void apply_pulse(unsigned id, int direction)
{
    if (id < FDD_COUNT && clock_pos && slots[id].drive) {
        drive_slot *slot = &slots[id];
        advance(slot,(unsigned)*clock_pos);
        /* FDC timer already supplies the exact spacing between pulses. */
        ps_floppy_pulses(slot->drive,direction,250);
        if (trace) always_log("Storage STEP %u %d\n",id,direction);
        slot->idle = 0;
    }
}
static void apply_fdd(unsigned id, int large, int max_track, int motor, int rpm, int track, unsigned gate)
{
    if (id >= FDD_COUNT) return;
    drive_slot *slot = get_slot(id, large ? PS_FLOPPY_525 : PS_FLOPPY_35, rpm, max_track);
    if (!slot) return;
    const ps_config *c = &slot->config;
    double radius = c->outer_mm - track*c->track_pitch_mm;
    if (radius < c->inner_mm) radius = c->inner_mm;
    if (radius > c->outer_mm) radius = c->outer_mm;
    slot->position = (c->outer_mm-radius)/(c->outer_mm-c->inner_mm);
    int target = motor ? (rpm > 0 ? rpm : (int)c->nominal_rpm) : 0;
    if (trace && target != slot->floppy_rpm) {
        ps_state state;
        ps_get_state(slot->drive,&state);
        always_log("Storage FDD %u motor %d target %d rpm actual %.2f current %.4f A frame %llu\n",
                   id,!!motor,target,state.rpm,state.current,(unsigned long long)state.frame);
    }
    slot->floppy_rpm = target;
    slot->running = !!motor;
    ps_command cmd = {target, radius, gate, 0};
    ps_command_set(slot->drive, &cmd);
    slot->idle = gate ? RATE/4 : 0;
}
static void apply_hdd(unsigned id, int stepper, unsigned rpm, double position, unsigned gate)
{
    if (id >= HDD_COUNT) return;
    drive_slot *slot = get_slot(FDD_COUNT + id, stepper ? PS_ST506 : PS_HDD, rpm, 0);
    if (!slot) return;
    slot->running = 1;
    slot->position = position > 1 ? 1 : position;
    ps_access(slot->drive, slot->position, gate, 1);
    slot->idle = gate ? RATE/10 : 0;
    if (trace) always_log("Storage HDD %u gate %u position %.6f\n",id,gate,slot->position);
}
void storage_physics_hdd_motor(unsigned id,int start)
{
    if (!timeline || id>=HDD_COUNT) return;
    synchronize();
    drive_slot *slot=&slots[FDD_COUNT+id];
    if (!slot->drive || slot->running==!!start) return;
    advance(slot,(unsigned)render_frame);
    if (scsi_models[id]) scsi_stopped[id]=!start;
    slot->running=!!start;
    slot->idle=0;
    ps_access(slot->drive,slot->position,PS_IDLE,slot->running);
}

void storage_physics_scsi_motor(unsigned id,int start)
{
    if (id<HDD_COUNT && scsi_models[id]) storage_physics_hdd_motor(id,start);
}

unsigned storage_physics_scsi_sense(unsigned id)
{
    if (!timeline || id>=HDD_COUNT || !scsi_models[id]) return 0;
    if (scsi_stopped[id]) return 2; /* 04/02, initialization required */
    if (!scsi_wait) return 0;
    drive_slot *slot=&slots[FDD_COUNT+id];
    synchronize();
    if (!slot->drive) return 0;
    advance(slot,(unsigned)render_frame);
    return (ps_hdd_lines(slot->drive)&PS_HDD_READY) ? 0 : 1;
}

static void apply_travel(unsigned id, uint32_t cylinders, double adjacent_us, double full_us)
{
    if (id >= HDD_COUNT) return;
    drive_slot *slot = &slots[FDD_COUNT + id];
    if (!slot->drive) return;
    const char *profile = ps_profile_name(slot->config.profile);
    /* A profile explicitly auditioned on another bus keeps its own
     * actuator. Generic disks inherit the 86Box preset's travel limits. */
    if (!profile || (!strcmp(profile,"seagate-st3120a") && slot->config.nominal_rpm == 3211 && full_us == 32000))
        ps_set_travel(slot->drive,cylinders,adjacent_us,full_us);
}

/* Sample on the emulation clock, never on the delayed playback clock.
 * Drain pending events before touching a drive owned by the worker.
 * A status poll has no side effects on the target, gates or settle timer. */
uint8_t storage_physics_hdd_lines(unsigned id)
{
    if (!timeline || id >= HDD_COUNT || *timeline < 0 || *timeline > BLOCK)
        return STORAGE_BOTH;
    synchronize();
    drive_slot *slot = &slots[FDD_COUNT + id];
    if (!slot->drive)
        return STORAGE_BOTH;
    advance(slot, (unsigned) render_frame);
    unsigned pins = ps_hdd_lines(slot->drive);
    if(track_mode&&slot->config.kind==PS_ST506){
        ps_state st;ps_get_state(slot->drive,&st);
        if(st.rpm>60&&st.phase<.0002*st.rpm/60.)pins|=2;
    }
    if (trace && slot->last_lines != pins + 1) {
        ps_state s;
        ps_get_state(slot->drive, &s);
        always_log("Storage HDD %u sampled at %.6f s READY=%u SEEK_COMPLETE=%u rpm=%.1f\n",
                   id, (elapsed + render_frame) / (double) RATE,
                   !!(pins & STORAGE_DRDY), !!(pins & STORAGE_DSC), s.rpm);
        slot->last_lines = pins + 1;
    }
    return (uint8_t) pins;
}

/* Readahead and writeback can ask whether another move fits the elapsed
 * time. An unsuccessful probe must leave the live target unchanged. */
double storage_physics_seek(unsigned id, double position, unsigned gate, double budget, double overhead)
{
    double total=storage_physics_access(id,position,gate,budget,overhead,0,0);
    return total<0 ? -1 : total-overhead;
}

double storage_physics_access(unsigned id,double position,unsigned gate,double budget,
                              double overhead,uint32_t sector,uint32_t spt)
{
    synchronize();
    if (!clock_pos || id >= HDD_COUNT) return -1;
    drive_slot *slot = &slots[FDD_COUNT + id];
    if (!slot->drive) return -1;
    advance(slot,(unsigned)*clock_pos);
    position = position > 1 ? 1 : position;
    double us = spt ? ps_scsi_sector_us(slot->drive,position,gate,sector,spt) : -1;
    if (us>=0) overhead=0; /* Already includes the sector wait. */
    else us=ps_seek_time_us(slot->drive,position,gate);
    if (us < 0) {
        /* Compatibility mode can accept commands before startup completes.
         * Preserve the last target, but never commit a cache budget probe. */
        if (scsi_models[id] && slot->running && !budget) {
            slot->position=position;
            ps_access(slot->drive,position,PS_IDLE,1);
        }
        return -1;
    }
    if (!budget || us+overhead <= budget) {
        slot->position = position;
        ps_access(slot->drive,position,gate,1);
        slot->idle = gate ? RATE/10 + (uint32_t)(us * RATE / 1e6) : 0;
        if (trace) always_log("Storage timing HDD %u gate %u position %.6f travel %.2f us other %.2f us\n",
                              id,gate,position,us,overhead);
    }
    return us+overhead;
}

double storage_physics_optical_wait(unsigned id)
{
    /* Predicting full lock here would charge the remaining spin-up
     * on every seek. Logical images use the drive's normal seek table. */
    if (!clock_pos || id>=CD_COUNT || !cdrom_image_optics(id)) return -1;
    synchronize();
    drive_slot *slot = &slots[FDD_COUNT + HDD_COUNT + id];
    if (!slot->drive || !slot->running) return -1;
    advance(slot,(unsigned)*clock_pos);
    return ps_seek_time_us(slot->drive,slot->position,PS_READ);
}

static void apply_optical(unsigned id, int dvd, uint32_t lba, uint32_t sectors, unsigned gate, int speed)
{
    if (id >= CD_COUNT) return;
    /* Replacing a CD with a DVD (or vice versa) reallocates the physics
       drive. Preserve the need to verify the newly seated disc. */
    const drive_slot *old=&slots[FDD_COUNT + HDD_COUNT + id];
    const int changed=old->drive && old->loading_known && old->bus_kind!=(dvd ? PS_DVD : PS_CD);
    const unsigned tracks=old->toc_tracks;
    drive_slot *slot = get_slot(FDD_COUNT + HDD_COUNT + id, dvd ? PS_DVD : PS_CD, 0, 0);
    if (!slot) return;
    if(changed) {
        ps_load_initial(slot->drive,1,1);
        slot->toc_tracks=tracks;
        if(!dvd) ps_optical_toc(slot->drive,tracks);
        slot->loading_known=1;
    }
    /* A short image occupies the inner part of a standard disc. */
    const uint32_t full = dvd ? 2295104u : 360000u;
    if (sectors < full) sectors=full;
    if (speed<1 || speed>64) speed=1;
    ps_optical_speed(slot->drive,speed);
    slot->running = 1;
    slot->position = lba < sectors ? (double)lba/sectors : 1;
    ps_access(slot->drive, slot->position, gate, 1);
    slot->idle = RATE*8;
    if (trace) always_log("Storage optical %u gate %u sector %u %dx\n",id,gate,lba,speed);
}
static void apply_eject(unsigned id)
{
    if (id >= CD_COUNT || !clock_pos) return;
    drive_slot *slot = &slots[FDD_COUNT + HDD_COUNT + id];
    if (!slot->drive || !slot->running) return;
    advance(slot, (unsigned)*clock_pos);
    slot->idle = slot->running = 0;
    ps_access(slot->drive, slot->position, PS_IDLE, 0);
}
static void render_block(int32_t *buffer, uint16_t frames, void *priv)
{
    (void)priv;
    if (frames > BLOCK) return;
    for (unsigned i = 0; i < sizeof(slots)/sizeof(slots[0]); ++i) {
        if (!slots[i].drive) continue;
        advance(&slots[i], frames);
        slots[i].rendered = 0;
    }
    if (fans) ps_fans_render(fans,mix,desk ? mount_load : NULL,frames);
    if (desk) {
        if (speaker_source)
            ps_surface_speaker(desk,mix,mount_load,speaker_block,frames);
        ps_surface_add(desk,mix,mount_load,frames);
        memset(mount_load,0,frames*sizeof(*mount_load));
    }
    for (unsigned f = 0; f < frames; ++f) {
        float v = mix[f] < -1 ? -1 : mix[f] > 1 ? 1 : mix[f];
        int sample = (int)(v * 32767);
        buffer[2*f] += sample;
        buffer[2*f+1] += sample;
        mix[f] = 0;
    }
}

/* Single producer on the emulation thread. The worker exclusively owns
 * the drive objects and mix[] from dispatch until the done event. No
 * pointer to emulated hardware crosses that boundary. */
enum operation { OP_PULSE, OP_FDD, OP_HDD, OP_TRAVEL, OP_MEDIA, OP_STOP };
typedef struct drive_event {
    enum operation op;
    unsigned id;
    int a, b, c, d, e, f;
    double x, y;
    uint32_t lba, sectors, generation;
    int frame;
    ps_optical_signal optical;
} drive_event;
enum { QUEUE_SIZE=512 };
static drive_event pending[QUEUE_SIZE], batch[QUEUE_SIZE];
static unsigned count, batch_count;
static thread_t *worker;
static event_t *wake, *done;
static int busy, quitting;
static int32_t delay[2*BLOCK];
static unsigned batch_frames, buffered;

static void dispatch(const drive_event *events, unsigned n)
{
    for (unsigned i=0; i<n; ++i) {
        const drive_event *p=&events[i];
        render_frame=p->frame;
        switch (p->op) {
            case OP_PULSE: apply_pulse(p->id,p->a); break;
            case OP_FDD: apply_fdd(p->id,p->a,p->b,p->c,p->d,p->e,p->f); break;
            case OP_HDD: apply_hdd(p->id,p->a,p->b,p->x,p->c); break;
            case OP_TRAVEL: apply_travel(p->id,p->lba,p->x,p->y); break;
            case OP_MEDIA:
                apply_optical(p->id,p->a,p->lba,p->sectors,p->b,p->c);
                slots[FDD_COUNT+HDD_COUNT+p->id].generation=p->generation;
                ps_optical_observe(slots[FDD_COUNT+HDD_COUNT+p->id].drive,
                                   p->optical.bins ? &p->optical : NULL);
                break;
            case OP_STOP: apply_eject(p->id); break;
        }
    }
}

static void render_storage(void *unused)
{
    (void)unused;
    for (;;) {
        thread_wait_event(wake,-1);
        thread_reset_event(wake);
        if (quitting) return;
        dispatch(batch,batch_count);
        /* Dispatch consumes exactly batch_frames from the delay line.
         * Its vacant tail belongs to the worker until done is signalled. */
        int32_t *out = delay + buffered;
        memset(out,0,2*batch_frames*sizeof(*out));
        render_block(out,batch_frames,NULL);
        thread_set_event(done);
    }
}

static void finish_block(void)
{
    if (!busy) return;
    thread_wait_event(done,-1);
    thread_reset_event(done);
    buffered+=2*batch_frames;
    if (!power_cut) {
        publish_optical();
        publish_floppy_flux();
    }
    busy=0;
}

static void start_worker(void)
{
    count=busy=quitting=0;
    buffered=2*BLOCK;
    memset(delay,0,sizeof(delay));
    if (!timeline || getenv("86BOX_STORAGE_INLINE")) return;
    wake=thread_create_event();
    done=thread_create_event();
    if (wake && done) worker=thread_create(render_storage,NULL);
    if (!worker) stop_worker();
}

static void stop_worker(void)
{
    if (worker) {
        finish_block();
        quitting=1;
        thread_set_event(wake);
        thread_wait(worker);
        worker=NULL;
    }
    if (wake) thread_destroy_event(wake);
    if (done) thread_destroy_event(done);
    wake=done=NULL;
    count=0;
}

/* Barrier for a controller reading mechanical state, or an unusually
 * full event batch. Apply every preceding command in sample order. */
static void synchronize(void)
{
    finish_block();
    dispatch(pending,count);
    count=0;
    render_frame=timeline ? *timeline : 0;
}

double storage_track_delay(unsigned id,uint32_t lba,double after)
{
    if(!storage_track_attached(id)||!timeline)return 0;
    synchronize();
    drive_slot *slot=&slots[FDD_COUNT+id];
    if(!slot->drive||!ports[id])return 0;
    advance(slot,(unsigned)render_frame);
    ps_state state;ps_get_state(slot->drive,&state);
    double wait=ps_port_wait(ports[id],lba,state.phase,state.rpm,after);
    if(trace)always_log("Track phase HDD %u LBA %u phase=%.9f rpm=%.5f after=%.3f wait=%.3f\n",
                        id,lba,state.phase,state.rpm,after,wait);
    return wait;
}
int storage_physics_sectors(unsigned id,unsigned heads,unsigned spt,unsigned tracks,
                            uint32_t first,uint32_t sectors,uint8_t *data,int write,
                            const char *image,int read_only,int create_86d)
{
    if(!flux_mode || !timeline || id>=HDD_COUNT || !heads || !spt || !tracks || !sectors ||
       *timeline<0 || *timeline>BLOCK)return 0;
    /* A null write buffer preflights the sidecar before backend writes. */
    if(!data&&(!write||media[id]))return 0;
    synchronize();
    drive_slot *slot=&slots[FDD_COUNT+id];
    if(!slot->drive)return 0;
    if(!media[id]){
        ps_config config=slot->config;
        unsigned fmt=ps_media_encoding(&config);
        if(!fmt)return 0;
        /* On the ST-506 interface the host controller determines the
         * channel code. ATA logical translation does not specify it. */
        if(slot->bus_kind==PS_ST506 && spt==26)fmt=PS_RLL27;
        config.fidelity=flux_mode==2 ? PS_DETAILED : PS_REALTIME;
        media[id]=ps_media_create(&config,fmt,heads,spt,64);
        if(!media[id])return -1;
        /* Sidecars belong to MFM/RLL disks, regardless of which mechanical
         * profile is selected for an ATA drive. */
        if(slot->bus_kind==PS_ST506&&image&&*image){
            size_t n=strlen(image);
            size_t len=n+sizeof(".psflux");
            char *path=malloc(len);
            if(!path){storage_physics_unmount(id);return -1;}
            int direct=n>=4&&(!strcmp(image+n-4,".86h")||!strcmp(image+n-4,".86H"));
            memcpy(path,image,n+1);
            /* Prefer 86D, then a legacy recording, then an installed 86H.
             * Only a new 86D may be created. A missing recording must not
             * be recreated between the probe and the recording open. */
            int existing=direct;
            if(!direct){
                static const char *const suffix[]={".86d",".psflux",".86h"};
                for(unsigned i=0;i<(track_mode?3u:2u);i++){
                    strcpy(path+n,suffix[i]);
                    if(plat_file_check(path)){existing=1;break;}
                }
            }
            int create=!existing&&!read_only&&create_86d==1;
            if(create)strcpy(path+n,".86d");
            int attach=existing||create;
            if(attach&&!ps_media_attach(media[id],path,tracks,
                         PS_STORE_BACKED|(read_only?PS_STORE_READONLY:0)|(create?0:PS_STORE_EXISTING)|
                         (create&&track_mode&&blank_media?PS_STORE_BLANK:0))){
                always_log("Cannot open magnetic state %s for HDD %u. Check profile, geometry and permissions. Convert legacy recordings with ps_86h pack.\n",path,id);
                free(path);storage_physics_unmount(id);return -1;
            }
            if(trace&&attach)always_log("Storage HDD %u magnetic state %s%s\n",id,path,read_only?" (read-only)":"");
            /* Temporary tracks still mirror sector writes to the image. */
            if(track_mode){
                /* Existing tracks carry their own blank/imported origin. */
                int blank=blank_media&&!existing;
                ports[id]=ps_port_open(media[id],attach?path:NULL,tracks,attach&&read_only,
                                        (direct||blank)?NULL:legacy_track,(void *)(uintptr_t)id);
                if(!ports[id]||(!direct&&!read_only&&!ps_port_mirror(ports[id],hdd_image_track_mirror,(void *)(uintptr_t)id))){
                    always_log("Cannot mount physical tracks on HDD %u\n",id);
                    free(path);storage_physics_unmount(id);return -1;
                }
                if(trace)always_log("Track HDD %u circular medium %s\n",id,existing?"existing":blank?"blank":"image");
            }
            free(path);
        }
        if(trace)always_log("Storage HDD %u magnetic channel %s %s\n",id,
            fmt==PS_MFM?"MFM":"RLL(2,7)",config.fidelity?"detailed":"realtime");
    }
    if(!data)return 0;
    advance(slot,(unsigned)render_frame);
    ps_state state;
    ps_get_state(slot->drive,&state);
    const ps_config *c=&slot->config;
    const double cylinder=(double)heads*spt;
    for(uint32_t i=0;i<sectors;i++){
        uint32_t lba=first+i;
        double pos=tracks>1 ? (uint32_t)(lba/cylinder)/(double)(tracks-1) : 0;
        if(pos>1)pos=1;
        ps_pass p;
        ps_media_pass(media[id],&p,NULL,pos);
        /* Controllers can prefetch before a mechanical command completes.
         * Use live head error only on the addressed and locked track. */
        if(state.locked && !state.seek_busy && fabs(state.radius-p.radius_mm)<.5*c->track_pitch_mm){
            double radius=p.radius_mm;
            ps_media_pass(media[id],&p,&state,pos);
            p.radius_mm=radius;
        }
        if(ports[id]){
            ps_port_head(ports[id],&state,&p);
            if(write==2){
                int ok=ps_port_format(ports[id],first,sectors,data,&p);
                if(trace)always_log("Track HDD %u format LBA %u slots=%u ok=%d\n",id,first,sectors,ok);
                return ok?0:-1;
            }
            ps_transfer tr={0};
            int ok=ps_port_sector(ports[id],lba,data+512u*(size_t)i,write,&p,&tr);
            faults[id]=tr.code;
            corrected[id]=tr.corrected;
            if(trace)always_log("Track HDD %u %s LBA %u slot=%u transitions=%u pulses=%u peak=%.3f attempt=%u error=%02x\n",
                id,write?"write":"read",lba,tr.slot,tr.transitions,tr.pulses,tr.peak_mv,tr.attempt,tr.code);
            if(!ok)return -1;
            continue;
        }
        uint8_t *sector=data+512u*(size_t)i;
        int rc=write ? ps_media_write(media[id],lba,sector,&p) :
                       ps_media_read(media[id],lba,sector,sector,&p);
        if(trace && (!i||rc!=PS_SECTOR_OK)){
            ps_recording r={0};
            ps_media_report(media[id],&r);
            ps_retention h={0};
            ps_media_retention(media[id],&h);
            always_log("Flux HDD %u %s LBA %u transitions=%u mA=%.2f peak_mV=%.3f cache=%u restored=%u age=%.9f status=%d\n",
                id,write?"write":"read",lba,r.transitions,r.rms_ma,r.peak_mv,r.cached,h.restored,h.years,rc);
        }
        if(rc==PS_SECTOR_UNREADABLE)return -1;
        if(rc!=PS_SECTOR_OK){storage_physics_unmount(id);return -1;}
    }
    return 0;
}

static void enqueue(drive_event cmd)
{
    if (!timeline || *timeline<0 || *timeline>BLOCK) return;
    if (count==QUEUE_SIZE) synchronize();
    cmd.frame=*timeline;
    pending[count++]=cmd;
}

uint32_t storage_physics_fdd_media(unsigned id,int large,int tracks,int motor,
                                   int rpm,int track,int inserted)
{
    if (!timeline || id>=FDD_COUNT) return 0;
    synchronize();
    apply_fdd(id,large,tracks,motor,rpm,track,PS_IDLE);
    drive_slot *slot=&slots[id];
    if (!slot->drive) return 0;
    if (!slot->loading_known) {
        ps_load_initial(slot->drive,!inserted,!inserted);
        slot->loading_known=1;
    }
    if (!ps_load_command(slot->drive,inserted ? PS_INSERT : PS_EJECT)) return 0;
    double delay_us=ps_load_remaining_us(slot->drive);
    if (trace) always_log("Storage FDD %u %s %.2f ms\n",id,inserted?"insert":"eject",delay_us*.001);
    return delay_us>0 ? (uint32_t)ceil(delay_us) : 0;
}

static uint64_t media_clock(void)
{
    return elapsed+(timeline && *timeline>0 ? (unsigned)*timeline : 0);
}

double storage_physics_optical_tray_remaining(unsigned id)
{
    if (!timeline || id>=CD_COUNT) return 0;
    uint64_t now=media_clock();
    return tray_deadline[id]>now ? (tray_deadline[id]-now)*1e6/RATE : 0;
}

double storage_physics_optical_tray(unsigned id,int open,int loaded,int dvd,int max_speed,unsigned tracks)
{
    if (!timeline || id>=CD_COUNT) return 0;
    synchronize();
    unsigned index=FDD_COUNT+HDD_COUNT+id;
    /* Preserve the inertia of the outgoing disc through braking. A
     * change of medium type is applied on the next spin command. */
    unsigned kind=slots[index].drive ? slots[index].bus_kind : dvd ? PS_DVD : PS_CD;
    drive_slot *slot=get_slot(index,kind,0,0);
    if (!slot) return 0;
    if (!slot->loading_known) {
        ps_load_initial(slot->drive,open || loaded==2,open ? loaded : loaded==2);
        slot->loading_known=1;
    }
    if (max_speed>0 && max_speed<=64) ps_optical_speed(slot->drive,max_speed);
    if(!open && loaded) {
        slot->toc_tracks=tracks && tracks<=99 ? tracks : 1;
        if(kind==PS_CD) ps_optical_toc(slot->drive,slot->toc_tracks);
    }
    slot->idle=slot->running=0;
    requests[id].read_speed=0;
    requests[id].speed=0;
    requests[id].gate=PS_IDLE;
    ps_load_state path;
    if (!ps_get_load(slot->drive,&path)) return 0;
    unsigned action=open ? PS_EJECT : !loaded ? PS_CLOSE_EMPTY :
                    (path.closed && !path.moving) || loaded==2 ? PS_EXCHANGE : PS_INSERT;
    if (!ps_load_command(slot->drive,action)) return 0;
    double delay_us=ps_load_remaining_us(slot->drive);
    tray_deadline[id]=media_clock()+(delay_us>0 ? (uint64_t)llround(delay_us*RATE/1e6) : 0);
    if (trace) always_log("Storage optical %u tray %s %.2f ms\n",id,
                          open ? "eject" : loaded ? "insert" : "close empty",delay_us*.001);
    return delay_us>0 ? delay_us : 0;
}

void storage_physics_pulse(unsigned id,int direction)
{
    enqueue((drive_event){.op=OP_PULSE,.id=id,.a=direction});
}
void storage_physics_fdd(unsigned id,int large,int tracks,int motor,int rpm,int track,unsigned gate)
{
    if (timeline && id<FDD_COUNT) floppy_starting[id]=!!motor;
    enqueue((drive_event){.op=OP_FDD,.id=id,.a=large,.b=tracks,.c=motor,.d=rpm,.e=track,.f=gate});
}
void storage_physics_hdd(unsigned id,int stepper,unsigned rpm,double position,unsigned gate)
{
    enqueue((drive_event){.op=OP_HDD,.id=id,.a=stepper,.b=rpm,.x=position,.c=gate});
}
void storage_physics_travel(unsigned id,uint32_t cylinders,double adjacent_us,double full_us)
{
    enqueue((drive_event){.op=OP_TRAVEL,.id=id,.lba=cylinders,.x=adjacent_us,.y=full_us});
}
void storage_physics_optical(unsigned id,int dvd,uint32_t lba,uint32_t sectors,unsigned gate,int speed)
{
    if (!timeline || id>=CD_COUNT) return;
    optical_request *r=&requests[id];
    uint32_t gap=lba>=r->lba ? lba-r->lba : r->lba-lba;
    const int idle=elapsed-r->last>=RATE*8;
    if (idle || gate!=PS_READ || speed!=r->speed) r->read_speed=0;
    const int acquire=!r->generation || gap>8 || speed!=r->speed || gate!=r->gate || idle;
    if (acquire) {
        ++r->generation;
        r->since=elapsed;
    }
    r->speed=speed;
    r->last=elapsed;
    r->gate=gate;
    r->lba=lba;
    drive_event event={.op=OP_MEDIA,.id=id,.a=dvd,.lba=lba,.sectors=sectors,
                       .b=gate,.c=speed,.generation=r->generation};
    ps_86o *im=cdrom_image_optics(id);
    if (im && acquire && gate==PS_IDLE && !lba && speed==1) {
        /* Base-speed acquisition precedes the first data command. */
        ps_86o_signal(im,0,1,&event.optical);
    } else if (im && gate==PS_READ && lba<ps_86o_sectors(im)) {
        const int valid=(detailed || acquire) ? ps_86o_signal(im,lba,0,&event.optical)
                                              : ps_86o_signal_fast(im,lba,&event.optical);
        if (valid && trace && acquire)
            always_log("Storage optical %u detector LBA %u apertures %u\n",id,lba,event.optical.bins);
    }
    enqueue(event);
}
void storage_physics_eject(unsigned id)
{
    if (id>=CD_COUNT) return;
    requests[id].read_speed=0;
    requests[id].speed=0;
    requests[id].gate=PS_IDLE;
    enqueue((drive_event){.op=OP_STOP,.id=id});
}
/* The CPU is parked. Only passive mechanics get a 20 ms host clock until
 * the last motor has stopped. No guest timers or disk transfers advance. */
int storage_physics_coasting(void)
{
    if (!timeline) return 0;
    finish_block();
    if (!power_cut) {
        synchronize();
        power_cut = 1;
        speaker_source = NULL;
        ps_fans_power_cut(fans);
        for (unsigned i=0; i<sizeof(slots)/sizeof(slots[0]); ++i) {
            drive_slot *slot = &slots[i];
            if (!slot->drive) continue;
            slot->running = slot->idle = 0;
            ps_access(slot->drive,slot->position,PS_IDLE,0);
        }
    }
    ps_cooling state = {0};
    if (fans) {
        ps_fans_sample(fans,&state);
        publish_rpm(&state);
    }
    double peak = 0;
    for (unsigned i=0; i<sizeof(slots)/sizeof(slots[0]); ++i) {
        if (!slots[i].drive) continue;
        ps_state motor;
        ps_get_state(slots[i].drive,&motor);
        if (motor.rpm > peak) peak = motor.rpm;
    }
    if (trace && !(coast_frames % RATE))
        always_log("Cooling power cut %u ms rpm %u/%u/%u spindle %.1f\n",
                   coast_frames / (RATE / 1000),state.rpm[0],state.rpm[1],state.rpm[2],peak);
    if (coast_frames < 30*RATE && (peak > 1 || state.rpm[0] || state.rpm[1] || state.rpm[2]))
        return 1;
    publish_rpm(NULL);
    /* Play the last completed block without scheduling another one. */
    if (worker && coast_frames && buffered) {
        coast_drain = 1;
        return 1;
    }
    stop_worker();
    return 0;
}

void storage_physics_mix(int32_t *buffer,uint16_t frames,void *priv)
{
    if (!timeline || !frames || frames>BLOCK) return;
    if (!power_cut) elapsed+=frames;
    /* The PIT and speaker integrator belong to the emulation thread.
     * Wait for the previous worker read before reusing its input. */
    finish_block();
    if (power_cut) {
        if (!worker) {
            render_block(buffer,frames,priv);
            coast_frames+=frames;
            return;
        }
        if (!coast_drain) coast_frames+=frames;
    } else {
        if (controlled) update_cooling(frames);
        if (speaker_source) {
            memset(speaker_block,0,2*frames*sizeof(*speaker_block));
            speaker_render_case(speaker_source,speaker_block,frames);
        }
    }
    if (!worker) {
        synchronize();
        render_block(buffer,frames,priv);
        publish_optical();
        publish_floppy_flux();
        return;
    }
    const unsigned samples = buffered < 2u*frames ? buffered : 2u*frames;
    for (unsigned i=0;i<samples;++i) buffer[i]+=delay[i];
    buffered-=samples;
    if (buffered) memmove(delay,delay+samples,buffered*sizeof(*delay));
    if (coast_drain) return;
    batch_frames=frames;
    batch_count=power_cut ? 0 : count;
    if (batch_count) {
        memcpy(batch,pending,batch_count*sizeof(*batch));
        count=0;
    }
    busy=1;
    thread_set_event(wake);
}
