/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_FOOTPRINT_H
#define PS_FOOTPRINT_H
#include "physical_media.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Apply once to a fresh ps_media_pass snapshot. turn is the fraction
 * of a mechanical revolution at the active portion of the track. */
void ps_footprint_apply(const ps_config *c,const ps_state *motion,double turn,ps_pass *p);

#ifdef __cplusplus
}
#endif
#endif
