/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_OPTICAL_MEDIA_H
#define PS_OPTICAL_MEDIA_H
#include "ps_86o.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Packed transitions, MSB first. A one toggles land/pit. Return the
 * number of channel cells, or zero. sensed applies local imperfections. */
PS_API unsigned ps_86o_transitions(ps_86o *image, uint32_t lba, int sensed,
                                   uint8_t *packed, unsigned capacity);
/* Return bytes, or zero on an unreadable sector. Clean dependency windows
 * can use nominal payload directly. full always runs the channel decoder. */
PS_API unsigned ps_86o_readback(ps_86o *image, uint32_t lba, int full,
                                void *out, unsigned capacity);
#ifdef __cplusplus
}
#endif
#endif
