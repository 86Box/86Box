/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_86H_H
#define PS_86H_H
#include "physical_track.h"
#include <sqlite3.h>
#include <stdio.h>
typedef struct ps_h ps_h;
typedef struct { uint64_t mask; uint32_t passes[64]; unsigned n; } h_track;
int h_path(const char *path);
FILE *h_file(const char *path,const char *mode);
void h_close(ps_h *h);
/* Writable 86H mounts share one exclusive image and volatile index
 * between the media store and its track port. */
int h_borrow(ps_h *h,const char *path,int ro,sqlite3 **db);
void h_release(ps_h *h);
ps_platter *ps_platter_open_shared(const char *path,unsigned cylinders,unsigned heads,
    unsigned capacity,int ro,ps_seed_track seed,void *user,ps_h *shared,int existing);
int h_open(const char *path,int flags,sqlite3 **db,ps_h **base);
int h_read(ps_h *h,sqlite3 *db,unsigned version,unsigned band,h_track *t,ps_domain *v);
int h_standalone(ps_h *h);
int h_legacy(ps_h *h);
int h_incomplete(ps_h *h);
unsigned h_length(ps_h *h,unsigned band);
int h_import(ps_h *h,unsigned band,unsigned spt,uint8_t *dst);
int h_embedded(ps_h *h);
unsigned h_tile_pack(ps_h *h,unsigned band,const ps_domain *v,unsigned n,
                     unsigned char *out,unsigned standard);
int h_mirror(ps_h *h,const uint8_t *token,unsigned n);
int h_export(FILE *fp,sqlite3 *db,ps_h *base,FILE *image);
int h_restore(ps_h *h,sqlite3 *db,sqlite3 *dest,FILE *image);
int h_verify(ps_h *h,sqlite3 *db);
#endif
