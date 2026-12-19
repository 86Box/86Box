/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_MASTER_H
#define PS_MASTER_H
#include "ps_86o.h"
#include <stddef.h>

/* Internal. One owner per image. All buffers are bounded, lazily
 * allocated and destroyed with the image, never with the drive. */
void *ps_master_cache(ps_86o *im,size_t bytes);
int ps_master_changed(ps_86o *im,uint32_t first,unsigned count);
int ps_master_legacy(ps_86o *im);
typedef struct ps_projection {
    uint32_t symbols[256];
    uint8_t mask[2048];
    unsigned preset,ready;
} ps_projection;
ps_projection *ps_master_projection(ps_86o *im);
void ps_project_init(ps_projection *p,unsigned kind,unsigned preset);
int ps_master_sensed(ps_86o *im,uint32_t lba,uint8_t *packed);
int ps_cd_master(ps_86o *im,uint32_t lba,uint8_t *packed);
int ps_dvd_master(ps_86o *im,uint32_t lba,uint8_t *packed);
unsigned ps_cd_recover(ps_86o *im,uint32_t lba,uint8_t *out,unsigned bytes);
unsigned ps_dvd_recover(ps_86o *im,uint32_t lba,uint8_t *out,unsigned bytes);
#endif
