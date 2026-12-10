/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Shared definitions for PCE floppy image formats (PSI, PRI, PFI).
 *
 * Authors: Hampa Hug <hampa@hampa.ch> (PCE)
 *          86Box Contributors
 */
#ifndef EMU_FLOPPY_PCE_COMMON_H
#define EMU_FLOPPY_PCE_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define PCE_TRACK_MAX_WORDS 53048u
#define PCE_TRACK_MAX_BYTES 106096u
#define PCE_TRACK_MAX_BITS  848768u

#define PCE_CRC32_POLY      0x1edc6f41u

/* Upper bounds for sizes read from image files. */
#define PCE_MAX_TEXT_SIZE   0x100000u  /* One TEXT chunk, and the whole comment */
#define PCE_MAX_SECTOR_SIZE 0xffffu    /* One PSI sector's data or weak mask */
#define PCE_MAX_PFI_DATA    0x1000000u /* One PFI DATA chunk (pulse stream) */

#define PCE_CHUNK_TEXT      0x54455854u /* "TEXT" */
#define PCE_CHUNK_TRAK      0x5452414bu /* "TRAK" */
#define PCE_CHUNK_DATA      0x44415441u /* "DATA" */
#define PCE_CHUNK_WEAK      0x5745414bu /* "WEAK" */
#define PCE_CHUNK_END       0x454e4420u /* "END " */

typedef struct pce_ciff_t {
    FILE    *fp;
    uint32_t crc;
    uint32_t ckid;
    uint32_t cksize;
    uint32_t size;
    uint8_t  in_chunk;
    uint8_t  crc_error;
} pce_ciff_t;

/* PCE BCLK events (bit offset on the track, 16.16 clock multiplier, 0 =
   restore nominal) are the 86F variable bit rate events, so they pass
   straight through to 86F tables and d86f_clock_scale_period(). */
/* Needs <86box/fdd.h> first. */
typedef d86f_clock_evt_t pce_bclk_evt_t;

static __inline uint16_t
pce_get_u16_be(const uint8_t *buf, size_t ofs)
{
    return ((uint16_t) buf[ofs] << 8) | (uint16_t) buf[ofs + 1];
}

static __inline uint32_t
pce_get_u32_be(const uint8_t *buf, size_t ofs)
{
    return ((uint32_t) buf[ofs] << 24) | ((uint32_t) buf[ofs + 1] << 16) |
           ((uint32_t) buf[ofs + 2] << 8) | (uint32_t) buf[ofs + 3];
}

static __inline void
pce_set_u16_be(uint8_t *buf, size_t ofs, uint16_t val)
{
    buf[ofs]     = (uint8_t) ((val >> 8) & 0xffu);
    buf[ofs + 1] = (uint8_t) (val & 0xffu);
}

static __inline void
pce_set_u32_be(uint8_t *buf, size_t ofs, uint32_t val)
{
    buf[ofs]     = (uint8_t) ((val >> 24) & 0xffu);
    buf[ofs + 1] = (uint8_t) ((val >> 16) & 0xffu);
    buf[ofs + 2] = (uint8_t) ((val >> 8) & 0xffu);
    buf[ofs + 3] = (uint8_t) (val & 0xffu);
}

static __inline int
pce_bit_get(const uint8_t *buf, uint32_t bit_pos)
{
    return (buf[bit_pos >> 3] >> (7u - (bit_pos & 7u))) & 1;
}

static __inline void
pce_bit_set(uint8_t *buf, uint32_t bit_pos, int val)
{
    const uint8_t mask = (uint8_t) (0x80u >> (bit_pos & 7u));
    if (val)
        buf[bit_pos >> 3] |= mask;
    else
        buf[bit_pos >> 3] &= (uint8_t) ~mask;
}

extern uint32_t pce_crc32_update(uint32_t crc, const void *buf, size_t cnt);
extern uint16_t pce_crc16_ccitt(uint16_t crc, const void *buf, size_t cnt);

extern void pce_ciff_init(pce_ciff_t *c, FILE *fp);
extern int  pce_ciff_read_id(pce_ciff_t *c);
extern int  pce_ciff_read(pce_ciff_t *c, void *buf, uint32_t cnt);
extern int  pce_ciff_read_crc(pce_ciff_t *c);

extern int pce_ciff_write_id(pce_ciff_t *c, uint32_t ckid, uint32_t size);
extern int pce_ciff_write(pce_ciff_t *c, const void *buf, uint32_t cnt);
extern int pce_ciff_write_crc(pce_ciff_t *c);
extern int pce_ciff_write_chunk(pce_ciff_t *c, uint32_t ckid, const void *buf, uint32_t size);

extern int pce_file_truncate(FILE *fp, int64_t size);

extern uint32_t pce_bits_write(uint8_t *buf, uint32_t max_bits, uint32_t bit_pos,
                               uint32_t val, unsigned cnt);

extern int      pce_detect_track_mfm(const uint8_t *data, uint32_t size_bits, uint32_t clock);
extern uint16_t pce_side_flags_from_clock(uint32_t clock, uint32_t size_bits, int is_mfm);
extern uint8_t  pce_disk_hole_from_clock(uint32_t max_clock);
extern uint32_t pce_default_track_bits(uint16_t side_flags);


#endif /* EMU_FLOPPY_PCE_COMMON_H */
