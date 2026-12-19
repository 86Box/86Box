/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_PICKUP_H
#define PS_PICKUP_H
#include "physical_track.h"
#include "ps_flux.h"
/* Combine finite-width strip responses on a small moving time window.
 * Storage uses Q48 turns. Only the detector input is local Q16 cells. */
int ps_capture(ps_platter *p,unsigned cylinder,unsigned head,uint64_t start,
               unsigned cells,double unit,ps_flux_config *c,ps_domain *tmp,
               ps_flux_transition *out,unsigned capacity,unsigned *count);
#endif
