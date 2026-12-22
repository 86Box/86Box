/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_TILE_H
#define PS_TILE_H
#include "physical_track.h"
#define PS_TILE_VERSION 3
#define PS_TILE_NATIVE 4
#define PS_TILE_CAPACITY (14u*PS_DOMAIN_LIMIT+1u)
/* V2 = raw little endian records. V3 = tagged raw or independent packed
 * tile. PS_TILE_NATIVE extends V3 with a short gap code (tag 3).
 * Callers own a PS_TILE_CAPACITY output buffer and PS_DOMAIN_LIMIT
 * domains. No dynamic allocation, external dictionaries or host state. */
uint32_t ps_tile_digest(const unsigned char *p,unsigned n);
unsigned ps_tile_encode(unsigned version,const ps_domain *v,unsigned n,unsigned char *out);
int ps_tile_decode(unsigned version,unsigned tile,const unsigned char *p,unsigned bytes,ps_domain *out);
#endif
