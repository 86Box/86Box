/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_NATIVE_H
#define PS_NATIVE_H
#include "physical_track.h"
#include <stdio.h>
#include <string.h>

typedef struct ps_h ps_h;
typedef struct { uint64_t mask; uint32_t passes[64]; unsigned n; } h_track;
/* Stable 86H row IDs and value tags. */
enum { N_GEOMETRY, N_ORIGIN, N_SCAR, N_REDO, N_MEDIUM, N_RECORD, N_DAMAGE,
       N_SECTOR, N_TILE, N_ACK, N_CLEAR };
enum { N_INT=1, N_REAL, N_TEXT, N_BYTES, N_NULL };
typedef struct {
    unsigned type, len;
    union { uint64_t u; double d; const unsigned char *data; };
} n_value;
#define N_U(x) ((n_value){.type=N_INT,.u=(x)})
#define N_D(x) ((n_value){.type=N_REAL,.d=(x)})
#define N_B(x,n) ((n_value){.type=N_BYTES,.len=(n),.data=(const unsigned char *)(x)})
#define N_S(x) ((n_value){.type=N_TEXT,.len=(unsigned)strlen(x),.data=(const unsigned char *)(x)})

FILE *h_file(const char *path,const char *mode);
int h_path(const char *path);
ps_h *n_open(const char *path,int ro,int existing,unsigned cylinders,unsigned heads,
             int blank,const n_value *medium);
void n_close(ps_h *h);
int n_attach(ps_h *h,const char *path,int ro,unsigned cylinders,unsigned heads,int *blank);
void n_detach(ps_h *h);
/* 1 = present, 0 = absent, -1 = error. Blob views last until next get. */
int n_get(ps_h *h,unsigned kind,uint32_t key,n_value *values);
unsigned n_scars(ps_h *h);
int n_stage(ps_h *h,unsigned kind,const n_value *values);
int n_commit(ps_h *h);
void n_cancel(ps_h *h);
int n_put(ps_h *h,unsigned kind,const n_value *values);
int n_tile(ps_h *h,unsigned band,unsigned tile,uint32_t *passes,ps_domain *v);
int n_lazy_mask(ps_h *h,unsigned band,uint64_t *mask);
int n_read(ps_h *h,unsigned band,h_track *t,ps_domain *v,ps_domain *scratch);
int h_embedded(ps_h *h);
int h_import(ps_h *h,unsigned band,unsigned spt,uint8_t *dst);
int h_mirror(ps_h *h,const uint8_t *token,unsigned n);
unsigned h_tile_pack(ps_h *h,unsigned band,const ps_domain *v,unsigned n,
                     unsigned char *out);
ps_platter *ps_platter_open_shared(const char *path,unsigned cylinders,unsigned heads,
    unsigned capacity,int ro,ps_seed_track seed,void *user,ps_h *shared,int existing);
#endif
