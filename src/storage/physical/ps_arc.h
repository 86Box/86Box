/* SPDX-License-Identifier: GPL-2.0-or-later
 * Private, single-owner platter interface. The seed can independently
 * reconstruct equal angular spans. Each starts with an absolute level.
 * Saved tiles override the seed. Writes materialize complete touched tiles. */
#ifndef PS_ARC_H
#define PS_ARC_H
#include "physical_track.h"
typedef int (*ps_arc_seed)(void *user,unsigned cyl,unsigned head,unsigned cache_index,
                           int fresh,unsigned arc,ps_domain *out,unsigned capacity);
void ps_platter_lazy(ps_platter *p,unsigned arcs,ps_arc_seed seed);
/* Borrowed until next platter operation. Absolute angular coordinates.
 * Returns zero for wrap or coating damage, requiring the general scan. */
int ps_platter_view(ps_platter *p,unsigned cyl,unsigned head,uint64_t start,uint64_t len,
                    const ps_domain **v,ps_window *w);
#endif
