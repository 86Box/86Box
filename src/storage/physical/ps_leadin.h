/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_LEADIN_H
#define PS_LEADIN_H
#include "ps_86o.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Single-session CD. Blocks are 75 Hz Q frames starting at the first
 * A0 point, with three copies of each item. A block includes its CRC. */
PS_API int ps_86o_leadin_q(ps_86o *im,uint32_t block,uint8_t q[12]);
/* Packed NRZI transitions including the Q bits. Capacity is in bytes.
 * Returns PS_86O_CD_BITS on success. */
PS_API int ps_86o_leadin_channel(ps_86o *im,uint32_t block,uint8_t *packed,unsigned capacity);
/* Decode one aligned complete cycle of contiguous 12-byte Q blocks.
 * Accepts one damaged repetition per point. INDEX 00 and stored sector
 * size are absent from Q, so this gives zero pregap and raw 2352 bytes. */
PS_API unsigned ps_86o_toc_decode(const uint8_t *q,unsigned blocks,ps_86o_track *out,unsigned capacity);
/* Decode a synthesized cycle and rejoin the image's pregap and storage
 * layout. Return track count, or zero without changing out on failure. */
PS_API unsigned ps_86o_toc_read(ps_86o *im,ps_86o_track *out,unsigned capacity);
/* ECMA-267 single-layer 120 mm DVD-ROM Physical Format Information. */
PS_API int ps_86o_dvd_pfi(ps_86o *im,uint8_t pfi[2048]);
#ifdef __cplusplus
}
#endif
#endif
