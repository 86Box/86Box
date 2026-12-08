/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Shared implementation for PCE floppy image formats (PSI, PRI, PFI).
 *
 * Authors: Hampa Hug <hampa@hampa.ch> (PCE)
 *          86Box Contributors
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#    include <io.h>
#else
#    include <unistd.h>
#endif

#include <wchar.h>
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/fdd.h>
#include <86box/fdd_pce_common.h>

static uint32_t pce_crc32_tab[256];
static int      pce_crc32_tab_ready = 0;

static void
pce_crc32_init_tab(void)
{
    if (pce_crc32_tab_ready)
        return;

    for (uint32_t i = 0; i < 256; i++) {
        uint32_t reg = i << 24;
        for (int j = 0; j < 8; j++) {
            if (reg & 0x80000000u)
                reg = (reg << 1) ^ PCE_CRC32_POLY;
            else
                reg <<= 1;
        }
        pce_crc32_tab[i] = reg;
    }
    pce_crc32_tab_ready = 1;
}

uint32_t
pce_crc32_update(uint32_t crc, const void *buf, size_t cnt)
{
    const uint8_t *src = (const uint8_t *) buf;

    pce_crc32_init_tab();

    while (cnt > 0) {
        const uint32_t val = (crc >> 24) ^ *(src++);
        crc                = (crc << 8) ^ pce_crc32_tab[val & 0xffu];
        cnt--;
    }

    return crc;
}

uint16_t
pce_crc16_ccitt(uint16_t crc, const void *buf, size_t cnt)
{
    const uint8_t *src = (const uint8_t *) buf;

    while (cnt > 0) {
        crc ^= (uint16_t) (*src++) << 8;
        for (int i = 0; i < 8; i++) {
            if (crc & 0x8000u)
                crc = (uint16_t) ((crc << 1) ^ 0x1021u);
            else
                crc = (uint16_t) (crc << 1);
        }
        cnt--;
    }

    return crc;
}

void
pce_ciff_init(pce_ciff_t *c, FILE *fp)
{
    c->fp        = fp;
    c->crc       = 0;
    c->ckid      = 0;
    c->cksize    = 0;
    c->size      = 0;
    c->in_chunk  = 0;
    c->crc_error = 0;
}

int
pce_ciff_read(pce_ciff_t *c, void *buf, uint32_t cnt)
{
    if (cnt > c->size)
        return 1;

    const size_t ret = fread(buf, 1, cnt, c->fp);
    c->size -= (uint32_t) ret;

    if (ret > 0)
        c->crc = pce_crc32_update(c->crc, buf, ret);

    return (ret != cnt);
}

int
pce_ciff_read_crc(pce_ciff_t *c)
{
    uint8_t buf[256];

    while (c->size > 0) {
        const uint32_t cnt = (c->size < sizeof(buf)) ? c->size : (uint32_t) sizeof(buf);
        if (pce_ciff_read(c, buf, cnt))
            return 1;
    }

    const uint32_t expected_crc = c->crc;
    c->size                     = 4;
    if (pce_ciff_read(c, buf, 4))
        return 1;

    if (pce_get_u32_be(buf, 0) != expected_crc) {
        c->crc_error = 1;
        return 1;
    }

    c->in_chunk = 0;
    return 0;
}

int
pce_ciff_read_id(pce_ciff_t *c)
{
    uint8_t buf[8];

    if (c->in_chunk) {
        if (pce_ciff_read_crc(c))
            return 1;
    }

    c->crc  = 0;
    c->size = 8;

    if (pce_ciff_read(c, buf, 8))
        return 1;

    c->ckid     = pce_get_u32_be(buf, 0);
    c->cksize   = pce_get_u32_be(buf, 4);
    c->size     = c->cksize;
    c->in_chunk = 1;

    return 0;
}

int
pce_ciff_write(pce_ciff_t *c, const void *buf, uint32_t cnt)
{
    if (cnt > c->size)
        return 1;

    const size_t ret = fwrite(buf, 1, cnt, c->fp);
    c->size -= (uint32_t) ret;

    if (ret > 0)
        c->crc = pce_crc32_update(c->crc, buf, ret);

    return (ret != cnt);
}

int
pce_ciff_write_id(pce_ciff_t *c, uint32_t ckid, uint32_t size)
{
    uint8_t buf[8];

    if (c->in_chunk) {
        if (pce_ciff_write_crc(c))
            return 1;
    }

    c->ckid   = ckid;
    c->cksize = size;
    pce_set_u32_be(buf, 0, ckid);
    pce_set_u32_be(buf, 4, size);

    c->crc  = 0;
    c->size = 8;
    if (pce_ciff_write(c, buf, 8))
        return 1;

    c->size     = size;
    c->in_chunk = 1;
    return 0;
}

int
pce_ciff_write_crc(pce_ciff_t *c)
{
    uint8_t buf[4];

    if (c->size != 0)
        return 1;

    pce_set_u32_be(buf, 0, c->crc);
    c->size = 4;
    if (pce_ciff_write(c, buf, 4))
        return 1;

    c->in_chunk = 0;
    return 0;
}

int
pce_ciff_write_chunk(pce_ciff_t *c, uint32_t ckid, const void *buf, uint32_t size)
{
    if (pce_ciff_write_id(c, ckid, size))
        return 1;
    if (size > 0 && pce_ciff_write(c, buf, size))
        return 1;
    if (pce_ciff_write_crc(c))
        return 1;
    return 0;
}

int
pce_file_truncate(FILE *fp, int64_t size)
{
    if (fp == NULL)
        return -1;
#ifdef _WIN32
    return _chsize_s(_fileno(fp), size);
#else
    return ftruncate(fileno(fp), (off_t) size);
#endif
}

uint32_t
pce_bits_write(uint8_t *buf, uint32_t max_bits, uint32_t bit_pos, uint32_t val, unsigned cnt)
{
    for (unsigned i = 0; i < cnt; i++) {
        if (bit_pos >= max_bits)
            break;
        const int bit = (int) ((val >> (cnt - 1u - i)) & 1u);
        pce_bit_set(buf, bit_pos, bit);
        bit_pos++;
    }
    return bit_pos;
}

int
pce_detect_track_mfm(const uint8_t *data, uint32_t size_bits, uint32_t clock)
{
    if (clock > 0 && clock <= 325000u)
        return 0;

    if (data == NULL || size_bits < 16u)
        return 1;

    uint16_t w1 = 0, w2 = 0, w3 = 0;
    uint32_t mfm_syncs = 0;
    uint32_t fm_marks  = 0;

    for (uint32_t i = 0; i < size_bits; i++) {
        const uint16_t bit = (uint16_t) pce_bit_get(data, i);
        w1                 = (uint16_t) ((w1 << 1) | (w2 >> 15));
        w2                 = (uint16_t) ((w2 << 1) | (w3 >> 15));
        w3                 = (uint16_t) ((w3 << 1) | bit);

        if (i >= 47u && w1 == 0x4489u && w2 == 0x4489u && w3 == 0x4489u)
            mfm_syncs++;

        if (i >= 15u && (w3 == 0xf57eu || w3 == 0xf56fu || w3 == 0xf56au))
            fm_marks++;
    }

    if (mfm_syncs > 0)
        return 1;
    if (fm_marks > 0)
        return 0;
    return 1;
}

uint16_t
pce_side_flags_from_clock(uint32_t clock, uint32_t size_bits, int is_mfm)
{
    const double rpm    = (size_bits > 0 && clock > 0) ? (60.0 * (double) clock / (double) size_bits) : 300.0;
    const int    is_360 = (rpm >= 330.0);
    uint16_t     rate;

    if (is_mfm) {
        if (clock >= 3000000u)
            rate = 5; /* 2000 kbps */
        else if (clock >= 1500000u)
            rate = 3; /* 1000 kbps */
        else if (clock >= 750000u)
            rate = 0; /* 500 kbps */
        else if (clock >= 550000u)
            rate = 1; /* 300 kbps */
        else
            rate = 2; /* 250 kbps */
    } else {
        if (clock >= 400000u)
            rate = 0; /* 250 kbps FM */
        else if (clock >= 275000u)
            rate = 1; /* 150 kbps FM */
        else
            rate = 2; /* 125 kbps FM */
    }

    return (uint16_t) (rate | (is_mfm ? 0x08u : 0x00u) | (is_360 ? 0x20u : 0x00u));
}

uint8_t
pce_disk_hole_from_clock(uint32_t max_clock)
{
    if (max_clock >= 1500000u)
        return 2; /* ED */
    if (max_clock >= 750000u)
        return 1; /* HD */
    return 0;     /* DD */
}

uint32_t
pce_default_track_bits(uint16_t side_flags)
{
    const int is_360 = (side_flags & 0x20u) != 0;
    const int is_mfm = (side_flags & 0x08u) != 0;
    uint32_t  bits;

    switch (side_flags & 0x07u) {
        case 0:
            bits = is_360 ? 166666u : 200000u;
            break;
        case 1:
            bits = is_360 ? 100000u : 120000u;
            break;
        case 2:
        default:
            bits = is_360 ? 83333u : 100000u;
            break;
        case 3:
            bits = is_360 ? 333333u : 400000u;
            break;
        case 5:
            bits = is_360 ? 666666u : 800000u;
            break;
    }

    if (!is_mfm)
        bits /= 2u;

    return bits;
}
