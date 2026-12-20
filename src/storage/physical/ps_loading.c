/* SPDX-License-Identifier: GPL-2.0-or-later
 * One media path per mechanism. An incoming disk cannot occupy the
 * guides until the preceding disk has come out. */
#include <stddef.h>
#include "ps_internal.h"

static int supported(const ps_drive *d)
{
    return d && (d->c.kind<=PS_FLOPPY_525 || d->c.kind>=PS_CD);
}

int ps_load_initial(ps_drive *d,int closed,int media)
{
    if (!supported(d) || d->loader.busy || d->brake_for_eject || d->queued_load) return 0;
    ps_loader_initial(d,!!closed);
    if(d->c.kind>=PS_CD) ps_optical_observe(d,NULL);
    d->loader.media=!!media && !!closed;
    if(d->c.kind>=PS_CD && d->loader.media) {
        d->loader.verify=1;
        d->loader.seat_envelope=1;
        d->loader.current_limit=0;
    }
    return 1;
}

int ps_get_load(const ps_drive *d,ps_load_state *out)
{
    if (!supported(d) || !out) return 0;
    const ps_loader *l=&d->loader;
    *out=(ps_load_state){l->position,l->velocity,l->current,l->clamp,l->shutter,l->force,
                         l->loaded,l->media,l->busy || d->brake_for_eject || d->queued_load,
                         d->brake_for_eject,l->stalled};
    return 1;
}

static void close_path(ps_drive *d,unsigned action)
{
    d->queued_load=0;
    d->loader.media=action==PS_INSERT;
    ps_loader_command(d,1);
}

int ps_load_command(ps_drive *d,unsigned action)
{
    if (!supported(d) || action>PS_EXCHANGE ||
        (action==PS_CLOSE_EMPTY && d->c.kind<PS_CD)) return 0;
    ps_loader *l=&d->loader;
    ps_read_cancel(d);
    if(d->c.kind>=PS_CD) ps_optical_observe(d,NULL);
    d->s.read_gate=d->s.write_gate=0;
    d->rest_frames=0;
    if (action==PS_EJECT || action==PS_EXCHANGE) {
        d->queued_load=action==PS_EXCHANGE ? PS_INSERT : 0;
        if (d->c.kind>=PS_CD) {
            /* Unload optics and brake with the disc still clamped. */
            d->cmd.rpm=d->s.target_rpm=0;
            d->cmd.gate=PS_IDLE;
            d->brake_for_eject=d->s.rpm>30;
        }
        if (!d->brake_for_eject) ps_loader_command(d,0);
    } else if (d->brake_for_eject || (l->busy && !l->target)) {
        d->queued_load=action;
    } else close_path(d,action);
    return 1;
}

double ps_loading_tick(ps_drive *d,int forecast)
{
    ps_loader *l=&d->loader;
    if (d->brake_for_eject) {
        if (d->s.rpm>30) return 0;
        d->brake_for_eject=0;
        ps_loader_command(d,0);
    }
    if (d->queued_load && !l->busy && !l->loaded) close_path(d,d->queued_load);
    double kick=0;
    if (forecast) ps_loader_step_motion(d);
    else kick=ps_loader_tick(d);
    if (l->stalled) d->queued_load=0;
    else if (!l->busy && !l->loaded) l->media=0;
    return kick;
}

double ps_load_remaining_us(const ps_drive *d)
{
    if (!supported(d)) return 0;
    /* The predictor shares no mutable sound state with playback. Only
     * the braking interval needs the full spindle and pickup solver. */
    ps_drive probe=*d;
    uint32_t n=0,limit=30u*probe.c.sample_rate;
    while (probe.loader.busy || probe.brake_for_eject || probe.queued_load) {
        if (n>=limit) return -1;
        ps_loading_tick(&probe,1);
        if (probe.brake_for_eject) {
            ps_servo_tick(&probe);
            ps_motor_tick(&probe);
        }
        probe.s.frame++;
        n++;
    }
    return probe.loader.stalled ? -1 : n*1e6/probe.c.sample_rate;
}
