/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_ST412_PORT_H
#define PS_ST412_PORT_H
#include "physical_media.h"
#include "physical_track.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ps_port ps_port;
typedef int (*ps_import_fn)(void *user,uint32_t first,unsigned count,uint8_t *bytes);
/* Callback must flush the compatibility image before reporting success.
 * Attaching replays any earlier interrupted update. */
typedef int (*ps_mirror_fn)(void *user,uint32_t first,unsigned count,const uint8_t *bytes);
PS_API int ps_port_mirror(ps_port *port,ps_mirror_fn writer,void *user);
typedef struct ps_transfer {
    unsigned code,slot,attempt,transitions,pulses,corrected;
    double peak_mv,shift_ns;
} ps_transfer;
/* Attach a controller to a magnetic image. Optional legacy import is
 * called only when a track is first assembled after a cache miss. */
PS_API ps_port *ps_port_open(ps_medium *source,const char *path,unsigned cylinders,
                             int readonly,ps_import_fn importer,void *user);
PS_API void ps_port_close(ps_port *port);
PS_API ps_platter *ps_port_platter(ps_port *port);
PS_API void ps_port_head(ps_port *port,const ps_state *motion,ps_pass *p);
/* check is valid through the next synchronous sector transfer only. */
PS_API void ps_port_long(ps_port *port,uint8_t *check,int write);
PS_API void ps_port_controller(ps_port *port,int precomp_cyl,int xt);
/* Select one physical pass for the next controller operation. Without
 * this call, synchronous library clients retain local read retries. */
PS_API void ps_port_attempt(ps_port *port,unsigned attempt);
/* Search from the projected arrival phase. UINT32_MAX means INDEX.
 * A negative result means one full revolution without a matching ID.
 * A scheduled transfer revalidates the selected slot with live head state. */
PS_API double ps_port_wait(ps_port *port,uint32_t lba,double phase,double rpm,double after_us);
PS_API int ps_port_bad_id(const ps_port *port);
PS_API int ps_port_sector(ps_port *port,uint32_t lba,uint8_t *data,int write,
                           const ps_pass *motion,ps_transfer *out);
PS_API int ps_port_format(ps_port *port,uint32_t first,unsigned count,const uint8_t *pairs,
                           const ps_pass *motion);
#ifdef __cplusplus
}
#endif
#endif
