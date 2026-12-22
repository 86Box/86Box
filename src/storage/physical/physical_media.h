/* SPDX-License-Identifier: GPL-2.0-or-later
 * One owner per medium. These additional exports do not change the
 * drive ABI. Sizes, clocks and currents use SI units as named below. */
#ifndef PS_PHYSICAL_MEDIA_H
#define PS_PHYSICAL_MEDIA_H
#include "physical_storage.h"
#ifdef __cplusplus
extern "C" {
#endif

enum ps_encoding { PS_AUTO_FORMAT, PS_MFM, PS_RLL27 };
enum ps_sector_status { PS_SECTOR_INVALID=-1, PS_SECTOR_UNREADABLE, PS_SECTOR_OK, PS_SECTOR_ABSENT };
typedef struct ps_medium ps_medium;
typedef struct ps_pass {
    double rpm, radius_mm;              /* mechanical snapshot */
    double write_ma, spacing_um, offtrack, age_years; /* offset in tracks */
    double dropout_cell, dropout_width, dropout_depth; /* cell units, fraction */
    uint32_t pass;                       /* read noise realization */
} ps_pass;
typedef struct ps_recording {
    uint32_t lba, encoding, cells, payload_cell, transitions, lost;
    uint32_t detected, rejected, status, cached;
    double clock_hz, radius_mm, precomp_ns, rms_ma, peak_mv, margin_mv, shift_ns, clock_ppm;
} ps_recording;

PS_API unsigned ps_media_encoding(const ps_config *c);
/* Bounded working set of 512-byte sectors. Use zero heads/spt to select
 * profile defaults. Other formats require explicit support, never guessed. */
PS_API ps_medium *ps_media_create(const ps_config *c,unsigned encoding,unsigned heads,
                                   unsigned spt,unsigned capacity);
PS_API void ps_media_destroy(ps_medium *m);
/* Attach before the first sector. UTF-8 path. Use the same geometry on
 * reopen. A backed store omits redundant 512-byte image data and therefore
 * needs backing supplied on cache misses. Standalone stores are self-contained.
 * The timestamp uses UTC unless PS_STORE_MANUAL is set on creation and reopen.
 * PS_STORE_EXISTING allows updates but never creates a missing recording.
 * PS_STORE_BLANK starts new backed tracks without importing image bytes. */
enum ps_store_flags { PS_STORE_BACKED=1, PS_STORE_READONLY=2, PS_STORE_MANUAL=4, PS_STORE_EXISTING=8, PS_STORE_BLANK=16 };
PS_API int ps_media_attach(ps_medium *m,const char *path,unsigned tracks,unsigned flags);
/* Reopen an existing sidecar using its saved geometry for offline work.
 * The returned medium is owned by the caller. */
PS_API ps_medium *ps_media_reopen(const char *path,int read_only);
PS_API double ps_media_elapsed(const ps_medium *m);
/* Add retention time to the entire medium, including untouched sectors.
 * A fresh write resets only that recording's age. A coating defect is
 * independent of writing. One patch per sector, zero width clears it. */
PS_API int ps_media_age(ps_medium *m,double years);
PS_API int ps_media_damage(ps_medium *m,uint32_t lba,double cell,double width,double depth);
typedef struct ps_retention {
    double years, defect_cell, defect_width, defect_depth;
    uint32_t restored, readonly;
} ps_retention;
PS_API int ps_media_retention(const ps_medium *m,ps_retention *out);
/* Initialize a pass using the actual drive state, or an ideal locked head
 * at the specified fraction of travel from the outer to the inner edge. */
PS_API int ps_media_pass(const ps_medium *m,ps_pass *p,const ps_state *motion,double position);
/* OK on a completed write, including a sub-coercive field. Verify by reading. */
PS_API int ps_media_write(ps_medium *m,uint32_t lba,const uint8_t *sector,const ps_pass *p);
/* Optional backing data seed a cold or externally changed sector. A null
 * backing requires a resident or standalone stored recording. On error
 * the destination is unchanged. */
PS_API int ps_media_read(ps_medium *m,uint32_t lba,const uint8_t *backing,uint8_t *sector,const ps_pass *p);
PS_API int ps_media_report(const ps_medium *m,ps_recording *r);
/* Last pass at angular cell coordinates. Supply one or both output arrays. */
PS_API int ps_media_scope(const ps_medium *m,double first,double step,unsigned samples,
                          float *write_ma,float *read_mv);
#ifdef __cplusplus
}
#endif
#endif
