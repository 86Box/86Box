/* SPDX-License-Identifier: GPL-2.0-or-later
 * One emulated sector per request. A physical pass is qualified by tracking
 * lock and angular position. No synthetic data or mutations of image files. */
#include "ps_internal.h"

void ps_read_cancel(ps_drive *d)
{
    if (d->s.read_status>=PS_READ_WAIT && d->s.read_status<=PS_READ_RETURN) {
        d->s.read_status=PS_READ_CANCELLED;
        d->s.read_gate=0;
        d->step_clock=0;
    }
}

int ps_read_start(ps_drive *d, const ps_read_request *req)
{
    if (!d || !req || (d->s.seek_busy && d->c.kind < PS_CD) ||
        (d->s.read_status>=PS_READ_WAIT && d->s.read_status<=PS_READ_RETURN) ||
        !(req->phase>=0 && req->phase<1) || !(req->position>=0 && req->position<=1) ||
        req->retries>255 || req->excursion>65535 ||
        !(req->step_us==0 || (req->step_us>=250 && req->step_us<=100000)) ||
        !(req->timeout_s>0 && req->timeout_s<=600)) return 0;
    if (!ps_access(d,req->position,PS_READ,1)) return 0;
    d->request=*req;
    d->deadline=d->s.frame+(uint64_t)ceil(req->timeout_s*d->c.sample_rate);
    d->read_radius=d->cmd.radius_mm;
    const double offset=req->excursion*d->c.track_pitch_mm;
    const double sign=d->c.outer_mm-d->read_radius>=offset ? 1 : -1;
    d->detour=ps_clip(d->read_radius+sign*offset,d->c.inner_mm,d->c.outer_mm);
    if (d->detour==d->read_radius && offset)
        d->detour=ps_clip(d->read_radius+offset,d->c.inner_mm,d->c.outer_mm);
    d->s.read_status=PS_READ_WAIT;
    d->s.read_gate=d->s.write_gate=0;
    d->s.read_attempts=d->s.read_failures=0;
    return 1;
}

static void move_to(ps_drive *d,double radius,uint32_t status)
{
    d->cmd.radius_mm=radius;
    d->step_clock=d->dt;
    d->settle=0;
    d->s.locked=0;
    d->s.read_status=status;
}

void ps_read_tick(ps_drive *d, double previous)
{
    ps_state *s=&d->s;
    const ps_read_request *q=&d->request;
    const int crossing=previous>s->phase ? q->phase>previous || q->phase<=s->phase :
                                           q->phase>previous && q->phase<=s->phase;
    s->read_gate=0;
    if (s->frame>=d->deadline) {
        s->read_status=PS_READ_TIMEOUT;
    } else if (!s->locked || s->seek_busy) {
        return;
    } else if (s->read_status==PS_READ_OUT) {
        move_to(d,d->read_radius,PS_READ_RETURN);
        return;
    } else {
        s->read_status=PS_READ_WAIT;
        if (!crossing) return;
        ++s->read_attempts;
        if (s->read_attempts>q->failures) {
            s->read_status=PS_READ_OK;
            s->read_gate=1;
        } else if (++s->read_failures<=q->retries) {
            if (q->excursion) move_to(d,d->detour,PS_READ_OUT);
            return;
        } else s->read_status=PS_READ_UNCORRECTABLE;
    }
    d->cmd.gate=PS_IDLE;
    d->cmd.radius_mm=d->read_radius;
    d->step_clock=0;
}
