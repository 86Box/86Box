/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_OPTICAL_CHANNEL_H
#define PS_OPTICAL_CHANNEL_H
#include "physical_storage.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS_CD_CHANNEL_BITS = 98 * 588,
    PS_DVD_CHANNEL_BITS = 26 * 1488,
    PS_CD_CHANNEL_BYTES = PS_CD_CHANNEL_BITS / 8,
    PS_DVD_CHANNEL_BYTES = PS_DVD_CHANNEL_BITS / 8
};

/* A one means a change of surface at the beginning of that cell.
 * Capacity in bytes, return value in bits. Zero indicates bad input.
 * CD: Mode 1 payload (2048), raw (2352) or raw + P-W (2448).
 * DVD: user payload (2048) or physical Recording Frame (2366).
 * See OPTICAL_CHANNEL.md for boundary conditions and limitations. */
/* Use the CD track's Q control nibble and INDEX 01 origin. Negative
 * relative_lba counts down the INDEX 00 pregap. */
PS_API int ps_channel_encode_track(unsigned kind, uint32_t lba, unsigned number,
                                  unsigned control, int32_t relative_lba,
                                  const uint8_t *sector, size_t bytes,
                                  uint8_t *packed, size_t capacity);
PS_API int ps_channel_encode_lba(unsigned kind, uint32_t lba,
                                 const uint8_t *sector, size_t bytes,
                                 uint8_t *packed, size_t capacity);
PS_API int ps_channel_encode(unsigned kind, const uint8_t *sector, size_t bytes,
                             uint8_t *packed, size_t capacity);
PS_API int ps_channel_decode(unsigned kind, const uint8_t *packed, size_t bits,
                             uint8_t *sector, size_t bytes);
PS_API uint32_t ps_channel_period_ps(unsigned kind);
PS_API int ps_channel_level(const uint8_t *packed, size_t bits, size_t cell);
PS_API int ps_channel_alter(uint8_t *packed, size_t bits, uint32_t first_cell,
                            uint32_t cell_count, int16_t edge_shift_q8,
                            uint16_t reflectivity_q15);

#ifdef __cplusplus
}
#endif
#endif
