/* SPDX-License-Identifier: GPL-2.0-or-later
 * Private sector codec. Each channel cell occupies one byte (0 or 1).
 * A one reverses the write field. See ps_codec.md for format assumptions.
 */
#ifndef PS_CODEC_H
#define PS_CODEC_H

#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PS_CODEC_MFM 1u
#define PS_CODEC_RLL27 2u
#define PS_CODEC_SECTOR_BYTES 512u
#define PS_CODEC_MAX_CELLS 10240u

/* Unknown or unsupported encodings return zero. Data offset is the
 * nominal first payload cell. RLL symbols may straddle byte boundaries. */
unsigned ps_codec_profile(const char *name);
unsigned ps_codec_cells(unsigned codec);
unsigned ps_codec_data_offset(unsigned codec);
/* Decode a physical ID without knowing the expected sector. count may
 * end in the gap before the data mark. Return 1 for a native valid ID,
 * -1 for a CRC-valid bad-track mark, 0 on failure (*lba unchanged).
 * Translated IDs using a private CRC seed need ps_codec_id instead. */
int ps_codec_header(unsigned fmt,const uint8_t *cells,unsigned count,unsigned heads,
                    unsigned spt,uint32_t *lba);
int ps_codec_id(unsigned codec,uint32_t lba,const uint8_t *cells,unsigned count,unsigned heads,unsigned spt);
int ps_codec_flag(unsigned codec,uint32_t lba,uint8_t *cells,unsigned heads,unsigned spt);
void ps_codec_long_encode(uint8_t *cells,const uint8_t *sector,const uint8_t check[4]);
int ps_codec_long_decode(const uint8_t *cells,uint8_t *sector,uint8_t check[4]);

/* Encoder returns cells written, or zero. Decoder returns 1 for an intact
 * sector and leaves the destination unmodified on all failures. */
unsigned ps_codec_encode(unsigned codec,uint32_t lba,const uint8_t *sector,
                         uint8_t *cells,unsigned capacity);
int ps_codec_decode(unsigned codec,uint32_t lba,const uint8_t *cells,
                    unsigned count,uint8_t *sector);
unsigned ps_codec_encode_chs(unsigned codec,uint32_t lba,const uint8_t *sector,
                             uint8_t *cells,unsigned capacity,unsigned heads,unsigned spt);
int ps_codec_decode_chs(unsigned codec,uint32_t lba,const uint8_t *cells,
                        unsigned count,uint8_t *sector,unsigned heads,unsigned spt);
#ifdef __cplusplus
}
#endif
#endif
