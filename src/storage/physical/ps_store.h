/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_STORE_H
#define PS_STORE_H
#include "physical_media.h"
#include "ps_flux.h"

typedef struct ps_store ps_store;
struct ps_h *ps_store_base(ps_store *s);
typedef struct { double cell,width,depth; } ps_defect;
typedef struct {
    uint64_t fingerprint, checksum;
    double born;
    ps_flux_config c;
    unsigned present;
    uint8_t input[512];
    ps_defect defect;
} ps_saved;

ps_store *ps_store_open(const char *path,unsigned flags,const char *profile,
                         unsigned encoding,unsigned heads,unsigned spt,unsigned tracks,
                         uint32_t *seed,double *wear);
void ps_store_close(ps_store *s);
int ps_store_readonly(const ps_store *s);
double ps_store_time(const ps_store *s);
int ps_store_age(ps_store *s,double years);
int ps_store_damage(ps_store *s,uint32_t lba,ps_defect d);
int ps_store_load(ps_store *s,uint32_t lba,ps_saved *r);
int ps_store_save(ps_store *s,uint32_t lba,const ps_saved *r,const uint8_t *input);
#endif
