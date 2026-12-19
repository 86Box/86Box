/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_OPTICAL_SIGNAL_H
#define PS_OPTICAL_SIGNAL_H
#include "ps_86o.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Time-ordered detector apertures. Value type, no references to image
 * storage. The media thread produces these, the servo owns a copy. */
#define PS_OPTICAL_BINS 196
typedef struct ps_optical_signal {
    unsigned kind, bins, leadin;
    uint32_t lba;
    struct { uint8_t light, edges, pits; } bin[PS_OPTICAL_BINS];
} ps_optical_signal;
PS_API int ps_86o_signal(ps_86o *im,uint32_t lba,int leadin,ps_optical_signal *out);
PS_API int ps_86o_signal_fast(ps_86o *im,uint32_t lba,ps_optical_signal *out);
PS_API int ps_optical_observe(ps_drive *d,const ps_optical_signal *signal);
PS_API unsigned ps_optical_pending(const ps_drive *d);
#ifdef __cplusplus
}
#endif
#endif
