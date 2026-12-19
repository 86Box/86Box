/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_HCODEC_H
#define PS_HCODEC_H
#include "physical_track.h"
#define H_RAW_MAX (4096u+PS_DOMAIN_LIMIT*36u)
typedef struct { unsigned code,spt,seed,band; } h_params;
unsigned h_encode(h_params p,const ps_domain *v,unsigned n,unsigned char *raw);
int h_decode(const unsigned char *raw,unsigned bytes,ps_domain *v,unsigned n);
#endif
