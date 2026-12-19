/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_86O_H
#define PS_86O_H
#include "physical_storage.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Single-owner, seekable optical container. Paths are UTF-8. */
typedef struct ps_86o ps_86o;
typedef struct ps_86o_track {
    uint32_t number, session, control, first_lba, sectors, sector_size, pregap;
} ps_86o_track;
typedef struct ps_86o_defect {
    uint32_t first_cell, cell_count;
    int16_t edge_shift_q8;
    uint16_t reflectivity_q15;
} ps_86o_defect;
#define PS_86O_MAX_DEFECTS 256u
#define PS_86O_MAX_TRACKS 99u
#define PS_86O_CD_BITS 57624u
#define PS_86O_DVD_BITS 38688u
#define PS_86O_MAX_BYTES 2448u

PS_API ps_86o *ps_86o_open(const char *path);
PS_API void ps_86o_close(ps_86o *image);
PS_API unsigned ps_86o_kind(ps_86o *image);
PS_API unsigned ps_86o_tracks(ps_86o *image);
PS_API uint32_t ps_86o_sectors(ps_86o *image);
PS_API int ps_86o_track_get(ps_86o *image,unsigned index,ps_86o_track *track);
/* Nominal sector, ignoring physical defects. Return bytes or zero. */
PS_API int ps_86o_read(ps_86o *image,uint32_t lba,void *data,uint32_t capacity);
/* Sector-local compression predictor for sparse overrides, also used by
 * revision 1. Use ps_86o_transitions for the continuous mastered stream. */
PS_API int ps_86o_nominal(ps_86o *image,uint32_t lba,const uint8_t *sector,unsigned bytes,
                          uint8_t *packed,unsigned capacity);
/* Return count of defects or bits of explicit transitions, zero if absent,
 * -1 on failure. NULL with zero capacity queries the length. */
PS_API int ps_86o_defects(ps_86o *image,uint32_t lba,ps_86o_defect *out,unsigned capacity);
PS_API int ps_86o_override(ps_86o *image,uint32_t lba,uint8_t *out,unsigned capacity_bytes);
PS_API int ps_86o_verify(ps_86o *image);

/* Exclusive creation. Append exactly one sector at a time in LBA order.
 * An override replaces the entire nominal transition stream before defects.
 * finish consumes the handle, even on failure. close aborts an unfinished
 * writer. Neither path overwrites existing files. */
PS_API ps_86o *ps_86o_create(const char *path,unsigned kind,const ps_86o_track *tracks,unsigned count);
PS_API int ps_86o_append(ps_86o *image,const void *data,unsigned bytes,
                         const ps_86o_defect *defects,unsigned count,
                         const uint8_t *transitions,unsigned bits);
PS_API int ps_86o_finish(ps_86o *image);
PS_API int ps_86o_pack_iso(const char *src,const char *dst,unsigned kind);
/* Single-track cooked data only. Discards physical metadata. */
PS_API int ps_86o_unpack_iso(const char *src,const char *dst);

#ifdef __cplusplus
}
#endif
#endif
