/* SPDX-License-Identifier: GPL-2.0-or-later
 * Angular medium. No sectors, framing, channel codes or host timestamps.
 * One owner. Coordinates in unsigned Q16.48 turns, modulo one revolution.
 */
#ifndef PS_PHYSICAL_TRACK_H
#define PS_PHYSICAL_TRACK_H
#include "physical_storage.h"
#ifdef __cplusplus
extern "C" {
#endif
#define PS_TURN (UINT64_C(1)<<48)
#define PS_MASK (PS_TURN-1)
#define PS_DOMAIN_LIMIT 200000u
typedef struct ps_platter ps_platter;
typedef struct ps_domain {
    uint64_t at;        /* absolute when seeding, relative to gate/window otherwise */
    int16_t level;      /* longitudinal remanence following this boundary, Q15 */
    uint16_t width;     /* physical transition width in units of 2^-32 turn */
    uint32_t born;      /* retention clock, 1/65536 year */
} ps_domain;
typedef struct ps_write_field {
    uint64_t start,length,powered; /* powered <= length, in angular units */
    double offset,runout,phase;    /* track pitches, track pitches, turns */
    double current_ma,coercive_ma,rise_ns,rpm;
    uint32_t now;
} ps_gate;
typedef struct ps_window {
    int16_t initial;
    uint32_t count,passes;
} ps_window;
typedef struct ps_pickup {
    double rpm,radius_mm,pw50_um,spacing_um,offset,wear,years;
    uint32_t seed,pass,detail;
} ps_pickup;
typedef int (*ps_pulse_sink)(void *user,uint64_t time_ps,double signed_mv);
/* Timed differential READ DATA edges relative to opening the read gate.
 * The callback's voltage is an instrumentation tap ahead of the separator. */
PS_API int ps_platter_read_data(ps_platter *p,unsigned cylinder,unsigned head,
                                 uint64_t start,uint64_t span,const ps_pickup *pickup,
                                 ps_pulse_sink sink,void *user);
/* Called once per cold track before applying saved angular tiles.
 * Supply sorted angular domains up to capacity or a negative error. */
typedef int (*ps_seed_track)(void *user,unsigned cyl,unsigned head,ps_domain *out,unsigned capacity);
/* NULL seed creates blank native media. NULL path selects a temporary store. */
PS_API ps_platter *ps_platter_open(const char *path,unsigned cylinders,unsigned heads,
                                   unsigned capacity,int readonly,ps_seed_track seed,void *user);
PS_API void ps_platter_close(ps_platter *p);
/* Per-open coherence token for controller caches. A new handle starts at
 * one. All bands touched by one committed write share a single revision.
 * Reads, evictions, failed writes and rollbacks leave the token unchanged. */
PS_API uint64_t ps_platter_revision(const ps_platter *p);
PS_API int ps_platter_scan(ps_platter *p,unsigned cyl,unsigned head,uint64_t start,uint64_t length,
                            ps_domain *out,unsigned capacity,ps_window *w);
/* Writes are atomic across touched surfaces and tracks. A successful weak
 * field may leave all domains intact. Transitions past powered are ignored. */
PS_API int ps_platter_write(ps_platter *p,unsigned cyl,unsigned head,const ps_gate *gate,
                             const ps_domain *changes,unsigned count);
/* Raw WRITE DATA. Each supplied time in ps toggles polarity. The driver
 * starts negative. Independent of logical layout and audio rate. */
PS_API int ps_platter_pulses(ps_platter *p,unsigned cyl,unsigned head,const ps_gate *gate,
                              const uint64_t *time_ps,unsigned count);
/* A radial coating scar attenuates existing and subsequent recordings. */
PS_API int ps_platter_scar(ps_platter *p,unsigned first_cyl,unsigned last_cyl,
                            unsigned first_head,unsigned last_head,uint64_t start,
                            uint64_t length,double depth);
#ifdef __cplusplus
}
#endif
#endif
