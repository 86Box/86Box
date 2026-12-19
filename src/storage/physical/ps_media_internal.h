/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_MEDIA_INTERNAL_H
#define PS_MEDIA_INTERNAL_H
#include "physical_media.h"
#include "ps_codec.h"
#include "ps_store.h"
typedef struct {
    uint64_t stamp, fingerprint;
    uint32_t lba;
    double born;
    ps_defect defect;
    unsigned restored;
    ps_flux_config written;
    ps_flux_stats stats;
    ps_flux_transition *flux;
    /* Optional scope stimulus, never used in detection or recovery. */
    uint8_t stimulus[PS_CODEC_MAX_CELLS/8];
} sector_record;

struct ps_medium {
    ps_config drive;
    unsigned format, heads, spt, size, capacity;
    int precomp, zones;
    uint64_t clock;
    ps_recording report;
    ps_store *store;
    ps_flux_config reader;
    sector_record *latest;
    uint8_t cells[PS_CODEC_MAX_CELLS];
    ps_flux_transition scratch[PS_CODEC_MAX_CELLS];
    sector_record entries[];
};


ps_flux_config ps_channel_config(const ps_medium *m,uint32_t lba,const ps_pass *p);
int ps_import_window(ps_medium *m,uint32_t lba,const uint8_t *backing,const ps_pass *p,int *cached);
#endif
