/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the PCE Sector Image (PSI) floppy format.
 *
 * Authors: Hampa Hug <hampa@hampa.ch> (PCE)
 *          86Box Contributors
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/random.h>
#include <86box/plat.h>
#include <86box/fdd.h>
#include <86box/fdd_common.h>
#include <86box/fdd_86f.h>
#include <86box/fdd_pce_common.h>
#include <86box/fdd_psi.h>
#include <86box/disksizes.h>

#define PSI_CHUNK_PSI  0x50534920u /* "PSI " */
#define PSI_CHUNK_SECT 0x53454354u /* "SECT" */
#define PSI_CHUNK_IBMF 0x49424d46u /* "IBMF" */
#define PSI_CHUNK_IBMM 0x49424d4du /* "IBMM" */
#define PSI_CHUNK_MACG 0x4d414347u /* "MACG" */
#define PSI_CHUNK_OFFS 0x4f464653u /* "OFFS" */
#define PSI_CHUNK_TIME 0x54494d45u /* "TIME" */

#define PSI_FORMAT_UNK     0x0000u
#define PSI_FORMAT_IBMF_DD 0x0100u
#define PSI_FORMAT_IBMF_HD 0x0101u
#define PSI_FORMAT_IBMM_DD 0x0200u
#define PSI_FORMAT_IBMM_HD 0x0201u
#define PSI_FORMAT_IBMM_ED 0x0202u
#define PSI_FORMAT_MACG    0x0300u

#define PSI_SECT_FLAG_COMP 0x01u
#define PSI_SECT_FLAG_ALT  0x02u
#define PSI_SECT_FLAG_CRC  0x04u

#define PSI_IBM_CRC_ID   0x01u
#define PSI_IBM_CRC_DATA 0x02u
#define PSI_IBM_DEL_DAM  0x04u
#define PSI_IBM_NO_DAM   0x08u

#define PSI_FLAG_CRC_ID   0x01u
#define PSI_FLAG_CRC_DATA 0x02u
#define PSI_FLAG_DEL_DAM  0x04u
#define PSI_FLAG_NO_DAM   0x08u

#define PSI_ENC_UNKNOWN 0u
#define PSI_ENC_FM_DD   1u
#define PSI_ENC_FM_HD   2u
#define PSI_ENC_MFM_DD  3u
#define PSI_ENC_MFM_HD  4u
#define PSI_ENC_MFM_ED  5u
#define PSI_ENC_GCR     6u

#define PSI_MAX_CYL  256
#define PSI_MAX_HEAD 2

typedef struct psi_sct_t {
    struct psi_sct_t *next;
    uint16_t          c;
    uint8_t           h;
    uint8_t           s;
    uint16_t          size;
    uint8_t           flags;
    uint8_t           encoding;
    uint32_t          cur_alt;
    uint8_t          *data;
    uint8_t          *weak;
    uint32_t          position;
    uint32_t          read_time;
    uint8_t           have_mfm_size;
    uint8_t           mfm_size;
    uint8_t           have_gcr_format;
    uint8_t           gcr_format;
    uint16_t          tag_cnt;
    uint8_t           tag[16];
    uint32_t          encoded_id_pos;
} psi_sct_t;

typedef struct psi_trk_t {
    psi_sct_t **sct;
    uint16_t    sct_cnt;
    uint16_t    sct_cap;
    uint8_t     present;
} psi_trk_t;

typedef struct psi_t {
    FILE           *fp;
    uint8_t         writable;
    uint8_t         dirty;
    uint8_t         has_weak;
    uint8_t         exporting;
    uint8_t         default_enc;
    int             sides;
    int             max_cyl;
    int             track_width;
    int             cur_track;
    uint16_t        disk_flags;
    uint16_t        current_side_flags[2];
    uint32_t        current_size_bits[2];
    uint8_t        *comment;
    size_t          comment_size;
    psi_trk_t       tracks[PSI_MAX_CYL][PSI_MAX_HEAD];
    psi_sct_t      *current_sector[2];
    uint8_t         track_data[2][PCE_TRACK_MAX_BYTES];
    uint8_t         track_surface[2][PCE_TRACK_MAX_BYTES];
    pce_bclk_evt_t *bclk[2];
    uint32_t        bclk_cnt[2];
} psi_t;

#ifdef ENABLE_PSI_LOG
int psi_do_log = ENABLE_PSI_LOG;

static void
psi_log(const char *fmt, ...)
{
    va_list ap;

    if (psi_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define psi_log(fmt, ...)
#endif

static uint8_t
psi_encoding_from_fmt(uint16_t fmt)
{
    switch (fmt) {
        case PSI_FORMAT_IBMF_DD:
            return PSI_ENC_FM_DD;
        case PSI_FORMAT_IBMF_HD:
            return PSI_ENC_FM_HD;
        case PSI_FORMAT_IBMM_DD:
            return PSI_ENC_MFM_DD;
        case PSI_FORMAT_IBMM_HD:
            return PSI_ENC_MFM_HD;
        case PSI_FORMAT_IBMM_ED:
            return PSI_ENC_MFM_ED;
        case PSI_FORMAT_MACG:
            return PSI_ENC_GCR;
        default:
            return PSI_ENC_UNKNOWN;
    }
}

static uint16_t
psi_fmt_from_encoding(uint8_t enc)
{
    switch (enc) {
        case PSI_ENC_FM_DD:
            return PSI_FORMAT_IBMF_DD;
        case PSI_ENC_FM_HD:
            return PSI_FORMAT_IBMF_HD;
        case PSI_ENC_MFM_DD:
            return PSI_FORMAT_IBMM_DD;
        case PSI_ENC_MFM_HD:
            return PSI_FORMAT_IBMM_HD;
        case PSI_ENC_MFM_ED:
            return PSI_FORMAT_IBMM_ED;
        case PSI_ENC_GCR:
            return PSI_FORMAT_MACG;
        default:
            return PSI_FORMAT_UNK;
    }
}

static int
psi_enc_is_fm(uint8_t enc)
{
    return (enc == PSI_ENC_FM_DD || enc == PSI_ENC_FM_HD);
}

static int
psi_enc_is_mfm(uint8_t enc)
{
    return (enc == PSI_ENC_MFM_DD || enc == PSI_ENC_MFM_HD || enc == PSI_ENC_MFM_ED);
}

static uint8_t
psi_derive_mfm_size(const psi_sct_t *sct)
{
    if (sct->have_mfm_size)
        return sct->mfm_size;

    uint32_t s = 128u;
    uint8_t  n = 0;
    while (n < 7u && s < sct->size) {
        s <<= 1;
        n++;
    }
    return n;
}

static psi_sct_t *
psi_sct_new(uint16_t c, uint8_t h, uint8_t s, uint32_t size)
{
    if (size > PCE_MAX_SECTOR_SIZE)
        return NULL;

    psi_sct_t *sct = (psi_sct_t *) calloc(1, sizeof(psi_sct_t));
    if (sct == NULL)
        return NULL;

    sct->c        = c;
    sct->h        = h;
    sct->s        = s;
    sct->size     = (uint16_t) size;
    sct->position = 0xffffffffu;
    if (size > 0) {
        sct->data = (uint8_t *) calloc(1, size);
        if (sct->data == NULL) {
            free(sct);
            return NULL;
        }
    }
    return sct;
}

static void
psi_sct_free_chain(psi_sct_t *sct)
{
    while (sct != NULL) {
        psi_sct_t *next = sct->next;
        free(sct->data);
        free(sct->weak);
        free(sct);
        sct = next;
    }
}

static void
psi_trk_free(psi_trk_t *trk)
{
    for (uint16_t i = 0; i < trk->sct_cnt; i++)
        psi_sct_free_chain(trk->sct[i]);
    free(trk->sct);
    memset(trk, 0, sizeof(*trk));
}

static void
psi_free_dev(psi_t *dev)
{
    if (dev == NULL)
        return;

    for (int c = 0; c < PSI_MAX_CYL; c++) {
        for (int h = 0; h < PSI_MAX_HEAD; h++)
            psi_trk_free(&dev->tracks[c][h]);
    }
    free(dev->bclk[0]);
    free(dev->bclk[1]);
    free(dev->comment);
    if (dev->fp != NULL)
        fclose(dev->fp);
    free(dev);
}

static int
psi_trk_add_sector(psi_trk_t *trk, psi_sct_t *sct)
{
    if (trk->sct_cnt >= trk->sct_cap) {
        const uint16_t new_cap = (trk->sct_cap == 0) ? 16u : (uint16_t) (trk->sct_cap * 2u);
        psi_sct_t    **tmp     = (psi_sct_t **) realloc(trk->sct, new_cap * sizeof(psi_sct_t *));
        if (tmp == NULL)
            return 1;
        trk->sct     = tmp;
        trk->sct_cap = new_cap;
    }
    trk->sct[trk->sct_cnt++] = sct;
    trk->present             = 1;
    return 0;
}

static psi_sct_t *
psi_sct_get_alt(psi_sct_t *sct, uint32_t idx)
{
    psi_sct_t *cur = sct;
    for (uint32_t i = 0; i < idx && cur != NULL; i++)
        cur = cur->next;
    return cur ? cur : sct;
}

static uint32_t
psi_sct_alt_count(const psi_sct_t *sct)
{
    uint32_t cnt = 0;
    while (sct != NULL) {
        cnt++;
        sct = sct->next;
    }
    return cnt;
}

static int
psi_sct_resize(psi_sct_t *sct, uint16_t new_size)
{
    if (new_size == sct->size)
        return 0;

    if (new_size == 0) {
        free(sct->data);
        free(sct->weak);
        sct->data = NULL;
        sct->weak = NULL;
        sct->size = 0;
        return 0;
    }

    uint8_t *nd = (uint8_t *) realloc(sct->data, new_size);
    if (nd == NULL)
        return 1;
    if (new_size > sct->size)
        memset(nd + sct->size, 0, new_size - sct->size);
    sct->data = nd;

    if (sct->weak != NULL) {
        uint8_t *nw = (uint8_t *) realloc(sct->weak, new_size);
        if (nw == NULL)
            return 1;
        if (new_size > sct->size)
            memset(nw + sct->size, 0, new_size - sct->size);
        sct->weak = nw;
    }

    sct->size = new_size;
    return 0;
}

static int
psi_add_comment(psi_t *dev, const uint8_t *buf, uint32_t size)
{
    if (size == 0)
        return 0;

    uint32_t i = 0;
    uint32_t n = size;
    if (buf[0] == 0x0a) {
        i = 1;
        n--;
    }
    if (n > 0 && buf[i + n - 1] == 0x0a)
        n--;
    if (n == 0)
        return 0;

    /* Keep the comment bounded; drop text that doesn't fit. */
    if ((n >= PCE_MAX_TEXT_SIZE) || (dev->comment_size >= (PCE_MAX_TEXT_SIZE - n)))
        return 0;

    const size_t extra = (dev->comment_size > 0) ? 1u : 0u;
    uint8_t     *tmp   = (uint8_t *) realloc(dev->comment, dev->comment_size + extra + n);
    if (tmp == NULL)
        return 1;

    if (extra)
        tmp[dev->comment_size++] = 0x0a;
    memcpy(tmp + dev->comment_size, buf + i, n);
    dev->comment_size += n;
    dev->comment = tmp;
    return 0;
}

static int
psi_parse_file(psi_t *dev)
{
    pce_ciff_t ciff;
    uint8_t    buf[24];
    psi_sct_t *last_sct = NULL;
    int        saw_end  = 0;

    pce_ciff_init(&ciff, dev->fp);

    if (pce_ciff_read_id(&ciff) || ciff.ckid != PSI_CHUNK_PSI || ciff.cksize < 4u)
        return 0;
    if (pce_ciff_read(&ciff, buf, 4) || pce_get_u16_be(buf, 0) != 0)
        return 0;
    dev->default_enc = psi_encoding_from_fmt(pce_get_u16_be(buf, 2));
    if (pce_ciff_read_crc(&ciff))
        return 0;

    while (pce_ciff_read_id(&ciff) == 0) {
        switch (ciff.ckid) {
            case PCE_CHUNK_END:
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                saw_end = 1;
                goto done;

            case PCE_CHUNK_TEXT:
                if ((ciff.cksize > 0) && (ciff.cksize <= PCE_MAX_TEXT_SIZE)) {
                    uint8_t *tbuf = (uint8_t *) malloc(ciff.cksize);
                    if (tbuf == NULL)
                        return 0;
                    if (pce_ciff_read(&ciff, tbuf, ciff.cksize) || psi_add_comment(dev, tbuf, ciff.cksize)) {
                        free(tbuf);
                        return 0;
                    }
                    free(tbuf);
                }
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PSI_CHUNK_SECT: {
                if (ciff.cksize < 8u)
                    return 0;
                if (pce_ciff_read(&ciff, buf, 8))
                    return 0;

                const uint16_t phys_c    = pce_get_u16_be(buf, 0);
                const uint8_t  phys_h    = buf[2];
                const uint8_t  s         = buf[3];
                const uint16_t size      = pce_get_u16_be(buf, 4);
                const uint8_t  sflags    = buf[6];
                const uint8_t  comp_byte = buf[7];

                psi_sct_t *sct = psi_sct_new(phys_c, phys_h, s, size);
                if (sct == NULL)
                    return 0;

                sct->encoding = dev->default_enc;
                if (sflags & PSI_SECT_FLAG_CRC)
                    sct->flags |= PSI_FLAG_CRC_DATA;
                if ((sflags & PSI_SECT_FLAG_COMP) && size > 0)
                    memset(sct->data, comp_byte, size);

                if (sflags & PSI_SECT_FLAG_ALT) {
                    if (last_sct == NULL) {
                        psi_sct_free_chain(sct);
                        return 0;
                    }
                    psi_sct_t *tail = last_sct;
                    while (tail->next != NULL)
                        tail = tail->next;
                    tail->next    = sct;
                    dev->has_weak = 1;
                } else {
                    if (phys_c >= PSI_MAX_CYL || phys_h >= PSI_MAX_HEAD) {
                        psi_sct_free_chain(sct);
                        return 0;
                    }
                    if (psi_trk_add_sector(&dev->tracks[phys_c][phys_h], sct)) {
                        psi_sct_free_chain(sct);
                        return 0;
                    }
                }

                last_sct = sct;
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
            }

            case PCE_CHUNK_DATA:
                if (last_sct == NULL || ciff.cksize > 65535u)
                    return 0;
                if (psi_sct_resize(last_sct, (uint16_t) ciff.cksize))
                    return 0;
                if (ciff.cksize > 0 && pce_ciff_read(&ciff, last_sct->data, ciff.cksize))
                    return 0;
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PCE_CHUNK_WEAK: {
                if (last_sct == NULL || ciff.cksize > 65535u)
                    return 0;
                if (ciff.cksize > last_sct->size && psi_sct_resize(last_sct, (uint16_t) ciff.cksize))
                    return 0;
                if (ciff.cksize > 0) {
                    const uint32_t weak_size = last_sct->size;
                    if (weak_size > PCE_MAX_SECTOR_SIZE)
                        return 0;
                    if (last_sct->weak == NULL) {
                        last_sct->weak = (uint8_t *) calloc(1, weak_size);
                        if (last_sct->weak == NULL)
                            return 0;
                    }
                    if (pce_ciff_read(&ciff, last_sct->weak, ciff.cksize))
                        return 0;
                    int any_weak = 0;
                    for (uint32_t i = 0; i < ciff.cksize; i++) {
                        if (last_sct->weak[i] != 0) {
                            any_weak = 1;
                            break;
                        }
                    }
                    if (any_weak)
                        dev->has_weak = 1;
                    else {
                        free(last_sct->weak);
                        last_sct->weak = NULL;
                    }
                }
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
            }

            case PSI_CHUNK_IBMF:
                if (last_sct == NULL || ciff.cksize < 6u)
                    return 0;
                if (pce_ciff_read(&ciff, buf, 6))
                    return 0;
                last_sct->c             = buf[0];
                last_sct->h             = buf[1];
                last_sct->s             = buf[2];
                last_sct->have_mfm_size = 1;
                last_sct->mfm_size      = buf[3];
                if (buf[4] & PSI_IBM_CRC_ID)
                    last_sct->flags |= PSI_FLAG_CRC_ID;
                if (buf[4] & PSI_IBM_CRC_DATA)
                    last_sct->flags |= PSI_FLAG_CRC_DATA;
                if (buf[4] & PSI_IBM_DEL_DAM)
                    last_sct->flags |= PSI_FLAG_DEL_DAM;
                if (buf[4] & PSI_IBM_NO_DAM)
                    last_sct->flags |= PSI_FLAG_NO_DAM;
                last_sct->encoding = (buf[5] == 1) ? PSI_ENC_FM_HD : PSI_ENC_FM_DD;
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PSI_CHUNK_IBMM:
                if (last_sct == NULL || ciff.cksize < 6u)
                    return 0;
                if (pce_ciff_read(&ciff, buf, 6))
                    return 0;
                last_sct->c             = buf[0];
                last_sct->h             = buf[1];
                last_sct->s             = buf[2];
                last_sct->have_mfm_size = 1;
                last_sct->mfm_size      = buf[3];
                if (buf[4] & PSI_IBM_CRC_ID)
                    last_sct->flags |= PSI_FLAG_CRC_ID;
                if (buf[4] & PSI_IBM_CRC_DATA)
                    last_sct->flags |= PSI_FLAG_CRC_DATA;
                if (buf[4] & PSI_IBM_DEL_DAM)
                    last_sct->flags |= PSI_FLAG_DEL_DAM;
                if (buf[4] & PSI_IBM_NO_DAM)
                    last_sct->flags |= PSI_FLAG_NO_DAM;
                if (buf[5] == 1)
                    last_sct->encoding = PSI_ENC_MFM_HD;
                else if (buf[5] == 2)
                    last_sct->encoding = PSI_ENC_MFM_ED;
                else
                    last_sct->encoding = PSI_ENC_MFM_DD;
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PSI_CHUNK_MACG:
                if (last_sct == NULL || ciff.cksize < 18u)
                    return 0;
                if (pce_ciff_read(&ciff, buf, 18))
                    return 0;
                last_sct->c               = pce_get_u16_be(buf, 0);
                last_sct->h               = buf[2];
                last_sct->s               = buf[3];
                last_sct->have_gcr_format = 1;
                last_sct->gcr_format      = buf[4];
                if (buf[5] & PSI_IBM_CRC_ID)
                    last_sct->flags |= PSI_FLAG_CRC_ID;
                if (buf[5] & PSI_IBM_CRC_DATA)
                    last_sct->flags |= PSI_FLAG_CRC_DATA;
                if (buf[5] & 0x04u)
                    last_sct->flags |= PSI_FLAG_NO_DAM;
                last_sct->encoding = PSI_ENC_GCR;
                last_sct->tag_cnt  = 12;
                memcpy(last_sct->tag, buf + 6, 12);
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PSI_CHUNK_OFFS:
                if (last_sct == NULL || ciff.cksize < 4u)
                    return 0;
                if (pce_ciff_read(&ciff, buf, 4))
                    return 0;
                last_sct->position = pce_get_u32_be(buf, 0);
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PSI_CHUNK_TIME:
                if (last_sct == NULL || ciff.cksize < 4u)
                    return 0;
                if (pce_ciff_read(&ciff, buf, 4))
                    return 0;
                last_sct->read_time = pce_get_u32_be(buf, 0);
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            default:
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
        }
    }

done:
    if (!saw_end)
        return 0;

    int      any_track = 0;
    int      saw_head1 = 0;
    int      max_cyl   = 0;
    uint32_t max_clock = 0;

    for (int c = 0; c < PSI_MAX_CYL; c++) {
        for (int h = 0; h < PSI_MAX_HEAD; h++) {
            psi_trk_t *trk = &dev->tracks[c][h];
            if (!trk->present)
                continue;
            any_track = 1;
            if (h == 1)
                saw_head1 = 1;
            if (c > max_cyl)
                max_cyl = c;

            for (uint16_t i = 0; i < trk->sct_cnt; i++) {
                const psi_sct_t *sct = trk->sct[i];
                uint32_t         clk = 500000u;
                switch (sct->encoding) {
                    case PSI_ENC_FM_DD:
                        clk = 250000u;
                        break;
                    case PSI_ENC_FM_HD:
                        clk = 500000u;
                        break;
                    case PSI_ENC_MFM_HD:
                        clk = 1000000u;
                        break;
                    case PSI_ENC_MFM_ED:
                        clk = 2000000u;
                        break;
                    default:
                        clk = 500000u;
                        break;
                }
                if (clk > max_clock)
                    max_clock = clk;
            }
        }
    }

    if (!any_track)
        return 0;

    if (max_clock == 0)
        max_clock = 500000u;

    dev->sides       = saw_head1 ? 2 : 1;
    dev->max_cyl     = max_cyl;
    dev->track_width = (max_cyl > 43) ? 1 : 0;

    const uint8_t hole = pce_disk_hole_from_clock(max_clock);
    dev->disk_flags    = (uint16_t) (0x1080u | (dev->has_weak ? 1u : 0u) | ((uint16_t) hole << 1) |
                                     ((dev->sides == 2) ? 8u : 0u));

    return 1;
}

static uint16_t
psi_side_flags_for_track(fdd_drive_t *drv, const psi_t *dev, int track, int side)
{
    uint8_t enc = dev->default_enc;

    if (track >= 0 && track < PSI_MAX_CYL && dev->tracks[track][side].present &&
        dev->tracks[track][side].sct_cnt > 0) {
        const psi_trk_t *trk = &dev->tracks[track][side];
        if (trk->sct[0]->encoding != PSI_ENC_UNKNOWN)
            enc = trk->sct[0]->encoding;

        if (enc == PSI_ENC_UNKNOWN) {
            uint32_t total_bytes = 0;
            for (uint16_t i = 0; i < trk->sct_cnt; i++)
                total_bytes += trk->sct[i]->size;
            if (total_bytes > 11000u)
                enc = PSI_ENC_MFM_ED;
            else if (total_bytes > 6500u)
                enc = PSI_ENC_MFM_HD;
            else
                enc = PSI_ENC_MFM_DD;
        }

        if (enc == PSI_ENC_MFM_HD) {
            uint32_t max_offs = 0;
            uint16_t s0_size  = trk->sct[0]->size;
            for (uint16_t i = 0; i < trk->sct_cnt; i++) {
                if (trk->sct[i]->position != 0xffffffffu && trk->sct[i]->position > max_offs)
                    max_offs = trk->sct[i]->position;
            }
            const int fits_360 = (max_offs <= 82000u) &&
                                 ((s0_size <= 512u && trk->sct_cnt <= 15u) ||
                                  (s0_size == 1024u && trk->sct_cnt <= 8u));
            if (fits_360 && (fdd_is_525(drv) || (trk->sct_cnt == 15u && s0_size == 512u) ||
                             (trk->sct_cnt == 8u && s0_size == 1024u)))
                return 0x28u; /* 500 kbps MFM, 360 RPM */
            return 0x08u;     /* 500 kbps MFM, 300 RPM */
        }
    }

    switch (enc) {
        case PSI_ENC_FM_DD:
            return 0x02u; /* 125 kbps FM, 300 RPM */
        case PSI_ENC_FM_HD:
            return 0x00u; /* 250 kbps FM, 300 RPM */
        case PSI_ENC_MFM_HD:
            return 0x08u; /* 500 kbps MFM, 300 RPM */
        case PSI_ENC_MFM_ED:
            return 0x0bu; /* 1000 kbps MFM, 300 RPM */
        case PSI_ENC_GCR:
            return 0x10u; /* GCR (non-FM/MFM) */
        case PSI_ENC_MFM_DD:
        default:
            return 0x0au; /* 250 kbps MFM, 300 RPM */
    }
}

static uint32_t
psi_encode_mfm_byte(uint8_t *buf, uint32_t max_bits, uint32_t pos, uint8_t val, uint8_t *last_bit)
{
    uint32_t word = 0;
    for (int i = 7; i >= 0; i--) {
        const uint8_t d = (uint8_t) ((val >> i) & 1u);
        const uint8_t c = (!d && !*last_bit) ? 1u : 0u;
        word            = (word << 2) | ((uint32_t) c << 1) | d;
        *last_bit       = d;
    }
    return pce_bits_write(buf, max_bits, pos, word, 16u);
}

static uint32_t
psi_encode_fm_byte(uint8_t *buf, uint32_t max_bits, uint32_t pos, uint8_t val)
{
    uint32_t word = 0;
    for (int i = 7; i >= 0; i--) {
        const uint8_t d = (uint8_t) ((val >> i) & 1u);
        word            = (word << 2) | 2u | d;
    }
    return pce_bits_write(buf, max_bits, pos, word, 16u);
}

static void
psi_add_bclk_evt(psi_t *dev, int side, uint32_t pos, uint32_t val)
{
    pce_bclk_evt_t *tmp = (pce_bclk_evt_t *) realloc(dev->bclk[side], (dev->bclk_cnt[side] + 1u) * sizeof(pce_bclk_evt_t));
    if (tmp == NULL)
        return;
    dev->bclk[side]                        = tmp;
    dev->bclk[side][dev->bclk_cnt[side]++] = (pce_bclk_evt_t) { .pos = pos, .val = val };
}

static void
psi_encode_weak_range(psi_t *dev, int side, uint32_t data_start_bit, const psi_sct_t *sct,
                      const psi_sct_t *alt, uint32_t write_len, int is_mfm, int for_export)
{
    if (write_len == 0)
        return;

    uint8_t *fuz = NULL;
    if (alt->weak != NULL) {
        fuz = (uint8_t *) calloc(1, write_len);
        if (fuz == NULL)
            return;
        const uint16_t n = (write_len < alt->size) ? (uint16_t) write_len : alt->size;
        memcpy(fuz, alt->weak, n);
    }

    if (for_export && sct->next != NULL) {
        if (fuz == NULL) {
            fuz = (uint8_t *) calloc(1, write_len);
            if (fuz == NULL)
                return;
        }
        for (const psi_sct_t *other = sct->next; other != NULL; other = other->next) {
            const uint32_t n = (write_len < other->size && write_len < sct->size) ? write_len
                             : (other->size < sct->size ? other->size : sct->size);
            for (uint32_t i = 0; i < n; i++)
                fuz[i] |= (uint8_t) (sct->data[i] ^ other->data[i]);
            if (other->weak != NULL) {
                const uint32_t nw = (write_len < other->size) ? write_len : other->size;
                for (uint32_t i = 0; i < nw; i++)
                    fuz[i] |= other->weak[i];
            }
        }
    }

    if (fuz == NULL)
        return;

    const uint32_t max_bits = dev->current_size_bits[side];
    int            prev_w   = 0;
    for (uint32_t i = 0; i < write_len * 8u; i++) {
        const int w = (fuz[i >> 3] >> (7u - (i & 7u))) & 1;
        if (w) {
            const uint32_t clk_bit = data_start_bit + (i * 2u);
            const uint32_t dat_bit = clk_bit + 1u;
            if (dat_bit < max_bits) {
                if (is_mfm && prev_w && clk_bit < max_bits) {
                    pce_bit_set(dev->track_surface[side], clk_bit, 1);
                    pce_bit_set(dev->track_data[side], clk_bit, 1);
                }
                pce_bit_set(dev->track_surface[side], dat_bit, 1);
                pce_bit_set(dev->track_data[side], dat_bit, 1);
            }
        }
        prev_w = w;
    }

    free(fuz);
}

static void
psi_build_side(fdd_drive_t *drv, int side, int for_export)
{
    psi_t *dev = (psi_t *) drv->local;
    side &= 1;

    free(dev->bclk[side]);
    dev->bclk[side]     = NULL;
    dev->bclk_cnt[side] = 0;
    memset(dev->track_surface[side], 0, sizeof(dev->track_surface[side]));

    const uint16_t sf = psi_side_flags_for_track(drv, dev, dev->cur_track, side);
    dev->current_side_flags[side] = sf;

    if (dev->cur_track < 0 || dev->cur_track >= PSI_MAX_CYL || !dev->tracks[dev->cur_track][side].present) {
        memset(dev->track_data[side], 0, sizeof(dev->track_data[side]));
        dev->current_size_bits[side] = pce_default_track_bits(sf);
        return;
    }

    const psi_trk_t *trk     = &dev->tracks[dev->cur_track][side];
    const int        is_fm   = ((sf & 0x18u) == 0x00u);
    const int        is_mfm  = ((sf & 0x18u) == 0x08u);

    if (!is_fm && !is_mfm) {
        memset(dev->track_data[side], 0, sizeof(dev->track_data[side]));
        dev->current_size_bits[side] = pce_default_track_bits(sf);
        return;
    }

    uint32_t track_bits = pce_default_track_bits(sf);

    /* Compute required track length if sectors overflow or have large OFFS. */
    uint32_t seq_bytes = is_mfm ? 96u : 40u;
    int      all_pos   = 1;
    uint32_t unpos_cnt = 0;
    for (uint16_t i = 0; i < trk->sct_cnt; i++) {
        const psi_sct_t *alt    = psi_sct_get_alt(trk->sct[i], for_export ? 0u : trk->sct[i]->cur_alt);
        const uint8_t    id_n   = psi_derive_mfm_size(alt);
        const uint32_t   id_len = 128u << (id_n < 8u ? id_n : 7u);
        if (alt->position == 0xffffffffu)
            all_pos = 0;
        else {
            uint32_t end_data_bits = alt->position + ((alt->flags & PSI_FLAG_NO_DAM) ? 48u : (id_len * 8u + 48u));
            if (i + 1u < trk->sct_cnt) {
                const psi_sct_t *next_alt = psi_sct_get_alt(trk->sct[i + 1u],
                                                            for_export ? 0u : trk->sct[i + 1u]->cur_alt);
                if (next_alt->position != 0xffffffffu && next_alt->position > alt->position &&
                    next_alt->position < end_data_bits)
                    end_data_bits = next_alt->position;
            }
            if (end_data_bits * 2u > track_bits)
                track_bits = end_data_bits * 2u;
        }
        if (alt->flags & PSI_FLAG_NO_DAM)
            seq_bytes += is_mfm ? 44u : 24u;
        else {
            seq_bytes += (is_mfm ? 62u : 38u) + id_len;
            unpos_cnt++;
        }
    }
    if (!all_pos && (seq_bytes + unpos_cnt * 4u) * 16u > track_bits)
        track_bits = (seq_bytes + unpos_cnt * 4u) * 16u;

    if (track_bits > PCE_TRACK_MAX_BITS)
        track_bits = PCE_TRACK_MAX_BITS;
    dev->current_size_bits[side] = track_bits;

    /* Pre-fill track with gap byte. */
    const uint8_t  gap_byte = is_mfm ? 0x4eu : 0xffu;
    const uint16_t gap_word = is_mfm ? 0x9254u : 0xffffu;
    const uint32_t fill_cnt = (track_bits + 15u) >> 4;
    for (uint32_t w = 0; w < fill_cnt && w < PCE_TRACK_MAX_WORDS; w++) {
        dev->track_data[side][w * 2u]     = (uint8_t) (gap_word >> 8);
        dev->track_data[side][w * 2u + 1] = (uint8_t) (gap_word & 0xffu);
    }

    uint32_t auto_gap3 = 24u;
    if (!all_pos && unpos_cnt > 0) {
        if (track_bits > seq_bytes * 16u) {
            auto_gap3 = (track_bits / 16u - seq_bytes) / unpos_cnt;
            if (auto_gap3 > 80u)
                auto_gap3 = 80u;
            if (auto_gap3 < 4u)
                auto_gap3 = 4u;
        } else {
            auto_gap3 = 4u;
        }
    }

    uint8_t  last_bit = 0;
    uint32_t pos      = (is_mfm ? 96u : 40u) * 16u;
    const uint32_t sync_len = is_mfm ? 12u : 6u;
    const uint32_t gap2_len = is_mfm ? 22u : 11u;
    /* 128 data bits (16 bytes) for MFM, 56 data bits (7 bytes = 6 sync + 1 IDAM) for FM (matches PCE fm_decode_idam). */
    const uint32_t pre_off  = is_mfm ? 128u : 56u;

    for (uint16_t i = 0; i < trk->sct_cnt; i++) {
        psi_sct_t       *sct = trk->sct[i];
        const psi_sct_t *alt = psi_sct_get_alt(sct, for_export ? 0u : sct->cur_alt);

        if (alt->position != 0xffffffffu) {
            const uint32_t sync_bit = (alt->position >= pre_off) ? 2u * (alt->position - pre_off) : 0u;
            if (sync_bit < track_bits)
                pos = sync_bit;
            last_bit = 0;
        }

        uint32_t limit_bit = track_bits;
        if (i + 1u < trk->sct_cnt) {
            const psi_sct_t *next_alt = psi_sct_get_alt(trk->sct[i + 1u],
                                                        for_export ? 0u : trk->sct[i + 1u]->cur_alt);
            if (next_alt->position != 0xffffffffu) {
                const uint32_t next_sync = (next_alt->position >= pre_off) ? 2u * (next_alt->position - pre_off) : 0u;
                if (next_sync > pos && next_sync < limit_bit)
                    limit_bit = next_sync;
            }
        }

        /* ID sync */
        for (uint32_t k = 0; k < sync_len && pos + 16u <= limit_bit; k++)
            pos = is_mfm ? psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, 0x00u, &last_bit)
                         : psi_encode_fm_byte(dev->track_data[side], limit_bit, pos, 0x00u);

        uint16_t crc = 0xffffu;
        if (is_mfm) {
            for (int k = 0; k < 3 && pos + 16u <= limit_bit; k++) {
                pos      = pce_bits_write(dev->track_data[side], limit_bit, pos, 0x4489u, 16u);
                last_bit = 1;
            }
            if (pos + 16u <= limit_bit)
                pos = psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, 0xfeu, &last_bit);
            crc = pce_crc16_ccitt(0xffffu, "\xa1\xa1\xa1\xfe", 4u);
        } else {
            if (pos + 16u <= limit_bit)
                pos = pce_bits_write(dev->track_data[side], limit_bit, pos, 0xf57eu, 16u);
            crc = pce_crc16_ccitt(0xffffu, "\xfe", 1u);
        }

        sct->encoded_id_pos = pos;

        const uint8_t id_n  = psi_derive_mfm_size(alt);
        uint8_t       id[4] = { (uint8_t) (alt->c & 0xffu), alt->h, alt->s, id_n };
        crc                 = pce_crc16_ccitt(crc, id, 4u);
        if (alt->flags & PSI_FLAG_CRC_ID)
            crc ^= 0xffffu;

        uint8_t id_with_crc[6] = { id[0], id[1], id[2], id[3], (uint8_t) (crc >> 8), (uint8_t) (crc & 0xffu) };
        for (int k = 0; k < 6 && pos + 16u <= limit_bit; k++)
            pos = is_mfm ? psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, id_with_crc[k], &last_bit)
                         : psi_encode_fm_byte(dev->track_data[side], limit_bit, pos, id_with_crc[k]);

        for (uint32_t k = 0; k < gap2_len && pos + 16u <= limit_bit; k++)
            pos = is_mfm ? psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, gap_byte, &last_bit)
                         : psi_encode_fm_byte(dev->track_data[side], limit_bit, pos, gap_byte);

        if (alt->flags & PSI_FLAG_NO_DAM)
            continue;

        const uint32_t dam_hdr_bits = (sync_len + (is_mfm ? 4u : 1u)) * 16u;
        if (pos + dam_hdr_bits > limit_bit)
            continue;

        /* Data sync + DAM */
        for (uint32_t k = 0; k < sync_len; k++)
            pos = is_mfm ? psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, 0x00u, &last_bit)
                         : psi_encode_fm_byte(dev->track_data[side], limit_bit, pos, 0x00u);

        const uint8_t dam = (alt->flags & PSI_FLAG_DEL_DAM) ? 0xf8u : 0xfbu;
        if (is_mfm) {
            for (int k = 0; k < 3; k++) {
                pos      = pce_bits_write(dev->track_data[side], limit_bit, pos, 0x4489u, 16u);
                last_bit = 1;
            }
            pos = psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, dam, &last_bit);
            crc = pce_crc16_ccitt(0xffffu, "\xa1\xa1\xa1", 3u);
            crc = pce_crc16_ccitt(crc, &dam, 1u);
        } else {
            const uint16_t fm_dam = (alt->flags & PSI_FLAG_DEL_DAM) ? 0xf56au : 0xf56fu;
            pos                   = pce_bits_write(dev->track_data[side], limit_bit, pos, fm_dam, 16u);
            crc                   = pce_crc16_ccitt(0xffffu, &dam, 1u);
        }

        const uint32_t data_start_bit = pos;
        const uint32_t id_len         = 128u << (id_n < 8u ? id_n : 7u);
        const uint32_t avail_bytes    = (limit_bit > data_start_bit) ? ((limit_bit - data_start_bit) / 16u) : 0u;
        const uint32_t target_len     = (alt->size <= id_len ||
                                         ((alt->flags & PSI_FLAG_CRC_ID) && alt->size + 2u <= avail_bytes))
                                            ? alt->size
                                            : id_len;
        const int      overlapping    = (limit_bit < track_bits) && (target_len + 2u > avail_bytes);
        const uint32_t write_len      = overlapping ? ((alt->size < avail_bytes) ? alt->size : avail_bytes)
                                                    : target_len;

        if (alt->read_time > 0 && alt->size > 0) {
            const uint32_t clk_val = (uint32_t) ((65536ULL * 8ULL * alt->size) / alt->read_time);
            psi_add_bclk_evt(dev, side, data_start_bit, clk_val);
        }

        for (uint32_t k = 0; k < write_len && pos + 16u <= limit_bit; k++) {
            const uint8_t b = (k < alt->size && alt->data != NULL) ? alt->data[k] : 0x00u;
            pos             = is_mfm ? psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, b, &last_bit)
                                     : psi_encode_fm_byte(dev->track_data[side], limit_bit, pos, b);
            crc             = pce_crc16_ccitt(crc, &b, 1u);
        }

        psi_encode_weak_range(dev, side, data_start_bit, sct, alt, write_len, is_mfm, for_export);

        if (alt->read_time > 0 && write_len > 0)
            psi_add_bclk_evt(dev, side, pos, 0u);

        if (!overlapping) {
            if (alt->flags & PSI_FLAG_CRC_DATA)
                crc ^= 0xffffu;
            const uint8_t crc_bytes[2] = { (uint8_t) (crc >> 8), (uint8_t) (crc & 0xffu) };
            for (int k = 0; k < 2 && pos + 16u <= limit_bit; k++)
                pos = is_mfm ? psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, crc_bytes[k], &last_bit)
                             : psi_encode_fm_byte(dev->track_data[side], limit_bit, pos, crc_bytes[k]);

            const uint32_t g3 = (alt->position == 0xffffffffu) ? auto_gap3 : 16u;
            for (uint32_t k = 0; k < g3 && pos + 16u <= limit_bit; k++)
                pos = is_mfm ? psi_encode_mfm_byte(dev->track_data[side], limit_bit, pos, gap_byte, &last_bit)
                             : psi_encode_fm_byte(dev->track_data[side], limit_bit, pos, gap_byte);
        }
    }
}

static uint16_t
psi_disk_flags(void *priv)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const psi_t       *dev = (const psi_t *) drv->local;
    return dev ? dev->disk_flags : 0;
}

static uint16_t
psi_side_flags(void *priv)
{
    const fdd_drive_t *drv  = (const fdd_drive_t *) priv;
    const psi_t       *dev  = (const psi_t *) drv->local;
    const int          side = fdd_get_head((void *) drv) & 1;

    if (dev == NULL)
        return 0x0a;
    return dev->current_side_flags[side];
}

static uint32_t
psi_get_raw_size(void *priv, int side)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const psi_t       *dev = (const psi_t *) drv->local;

    if (dev == NULL)
        return 100000u;

    side &= 1;
    return dev->current_size_bits[side] ? dev->current_size_bits[side] : 100000u;
}

static int32_t
psi_extra_bit_cells(void *priv, int side)
{
    return (int32_t) psi_get_raw_size(priv, side);
}

static uint16_t *
psi_encoded_data(void *priv, int side)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    return (uint16_t *) dev->track_data[side & 1];
}

static uint16_t *
psi_surface_data(void *priv, int side)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    if (!dev->has_weak)
        return NULL;

    return (uint16_t *) dev->track_surface[side & 1];
}

static uint64_t
psi_byteperiod(void *priv)
{
    fdd_drive_t *drv         = (fdd_drive_t *) priv;
    const psi_t *dev         = (const psi_t *) drv->local;
    uint64_t     base_period = d86f_byteperiod(priv);

    if (dev == NULL || fdd_get_turbo(drv))
        return base_period;

    const int side = fdd_get_head(drv) & 1;
    if (dev->bclk_cnt[side] == 0)
        return base_period;

    return d86f_clock_scale_period(base_period, dev->bclk[side], dev->bclk_cnt[side], d86f_get_track_pos(drv));
}

static uint32_t
psi_clock_events(void *priv, int side, uint32_t *base_hz, const d86f_clock_evt_t **evts)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const psi_t       *dev = (const psi_t *) drv->local;

    side &= 1;
    *base_hz = 0;
    *evts    = NULL;

    if (dev == NULL || (dev->current_side_flags[side] & 0x10))
        return 0;

    *base_hz = d86f_rate_code_hz(dev->current_side_flags[side]);
    *evts    = dev->bclk[side];
    return dev->bclk_cnt[side];
}

static void
psi_read_revolution(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    if (dev == NULL || dev->cur_track < 0 || dev->cur_track >= PSI_MAX_CYL)
        return;

    for (int side = 0; side < dev->sides; side++) {
        psi_trk_t *trk = &dev->tracks[dev->cur_track][side];
        if (!trk->present)
            continue;

        int has_alt = 0;
        for (uint16_t i = 0; i < trk->sct_cnt; i++) {
            psi_sct_t *sct = trk->sct[i];
            if (sct->next != NULL) {
                const uint32_t cnt = psi_sct_alt_count(sct);
                sct->cur_alt       = (sct->cur_alt + 1u) % cnt;
                has_alt            = 1;
            }
        }
        if (has_alt)
            psi_build_side(drv, side, 0);
    }
}

static void
psi_seek(void *priv, int track)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    if (dev == NULL)
        return;

    if (!dev->track_width && fdd_doublestep_40(drv))
        track /= 2;
    if (track < 0)
        track = 0;

    dev->cur_track = track;
    d86f_set_cur_track(drv, track);

    dev->current_sector[0] = NULL;
    dev->current_sector[1] = NULL;

    psi_build_side(drv, 0, dev->exporting);
    psi_build_side(drv, 1, dev->exporting);
}

static void
psi_set_sector(void *priv, int side, uint8_t c, uint8_t h, uint8_t r, uint8_t n)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    side &= 1;
    dev->current_sector[side] = NULL;
    if (dev->cur_track < 0 || dev->cur_track >= PSI_MAX_CYL)
        return;

    const psi_trk_t *trk = &dev->tracks[dev->cur_track][side];
    if (!trk->present)
        return;

    const uint32_t cur_pos   = d86f_get_track_pos(drv);
    const uint32_t track_len = dev->current_size_bits[side] ? dev->current_size_bits[side] : 100000u;
    psi_sct_t     *best      = NULL;
    uint32_t       best_dist = 0xffffffffu;

    for (uint16_t i = 0; i < trk->sct_cnt; i++) {
        psi_sct_t       *sct = trk->sct[i];
        const psi_sct_t *alt = psi_sct_get_alt(sct, sct->cur_alt);
        if ((alt->c & 0xffu) == c && alt->h == h && alt->s == r && psi_derive_mfm_size(alt) == n) {
            const uint32_t d1   = (cur_pos >= sct->encoded_id_pos) ? (cur_pos - sct->encoded_id_pos)
                                                                   : (sct->encoded_id_pos - cur_pos);
            const uint32_t dist = (d1 <= track_len / 2u) ? d1 : (track_len - d1);
            if (dist < best_dist) {
                best_dist = dist;
                best      = sct;
            }
        }
    }

    dev->current_sector[side] = best;
}

static uint8_t
psi_read_data(void *priv, int side, uint16_t pos)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const psi_t       *dev = (const psi_t *) drv->local;

    side &= 1;
    if (dev == NULL)
        return 0x00u;

    const psi_sct_t *sct = dev->current_sector[side];
    if (sct != NULL) {
        const psi_sct_t *alt = psi_sct_get_alt((psi_sct_t *) sct, sct->cur_alt);
        if (alt != NULL && pos < alt->size && alt->data != NULL) {
            uint8_t b = alt->data[pos];
            if (alt->weak != NULL && alt->weak[pos] != 0)
                b = (uint8_t) ((b & ~alt->weak[pos]) | ((uint8_t) random_generate() & alt->weak[pos]));
            return b;
        }
    }

    /* Past the stored data (a long read, or READ TRACK running on past the
       sector), return what the encoded track holds there: CRC, gap and the
       following sectors, as a real controller would. */
    return d86f_decode_current_byte(priv, side);
}

static void
psi_write_data(void *priv, int side, uint16_t pos, uint8_t data)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    side &= 1;
    if (dev == NULL || !dev->writable || drv->writeprot)
        return;

    psi_sct_t *sct = dev->current_sector[side];
    if (sct == NULL || pos >= sct->size)
        return;

    if (pos == 0) {
        sct->flags &= (uint8_t) ~(PSI_FLAG_CRC_DATA | PSI_FLAG_NO_DAM);
        if (drv->xfer.deleted)
            sct->flags |= PSI_FLAG_DEL_DAM;
        else
            sct->flags &= (uint8_t) ~PSI_FLAG_DEL_DAM;

        free(sct->weak);
        sct->weak = NULL;
        psi_sct_free_chain(sct->next);
        sct->next    = NULL;
        sct->cur_alt = 0;
    }

    sct->data[pos] = data;
    dev->dirty     = 1;
}

static int
psi_format_track(void *priv, int side, const d86f_format_id_t *ids, uint16_t count, uint8_t fill)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    side &= 1;
    if (dev == NULL || !dev->writable || drv->writeprot)
        return 0;
    if (dev->cur_track < 0 || dev->cur_track >= PSI_MAX_CYL)
        return 0;
    if (side && dev->sides < 2) {
        dev->sides = 2;
        dev->disk_flags |= 8u;
    }
    if (dev->cur_track > dev->max_cyl)
        dev->max_cyl = dev->cur_track;

    const int is_mfm   = drv->ctrl->is_mfm(drv->ctrl_priv);
    const int bit_rate = drv->ctrl->get_bit_rate(drv->ctrl_priv);
    uint8_t   enc      = PSI_ENC_MFM_DD;
    if (is_mfm) {
        if (bit_rate == 0)
            enc = PSI_ENC_MFM_HD;
        else if (bit_rate == 3)
            enc = PSI_ENC_MFM_ED;
        else
            enc = PSI_ENC_MFM_DD;
    } else {
        enc = (bit_rate == 0) ? PSI_ENC_FM_HD : PSI_ENC_FM_DD;
    }

    psi_trk_t *trk = &dev->tracks[dev->cur_track][side];
    psi_trk_free(trk);
    trk->present = 1;

    for (uint16_t i = 0; i < count; i++) {
        const uint8_t  n     = ids[i][3] & 7u;
        const uint16_t ssize = (uint16_t) (128u << n);
        psi_sct_t     *sct   = psi_sct_new(ids[i][0], ids[i][1], ids[i][2], ssize);
        if (sct == NULL)
            return 0;
        sct->have_mfm_size = 1;
        sct->mfm_size      = n;
        sct->encoding      = enc;
        if (ssize > 0)
            memset(sct->data, fill, ssize);
        if (psi_trk_add_sector(trk, sct)) {
            psi_sct_free_chain(sct);
            return 0;
        }
    }

    psi_build_side(drv, side, 0);
    dev->dirty = 1;
    return 1;
}

static int
psi_save_sector(pce_ciff_t *ciff, const psi_sct_t *sct, int phys_c, int phys_h, int is_alt, uint8_t def_enc)
{
    uint8_t hdr[18];

    int     uniform   = 1;
    uint8_t fill_byte = (sct->size > 0 && sct->data != NULL) ? sct->data[0] : 0;
    for (uint16_t i = 1; i < sct->size; i++) {
        if (sct->data[i] != fill_byte) {
            uniform = 0;
            break;
        }
    }

    uint8_t sflags = 0;
    if (uniform)
        sflags |= PSI_SECT_FLAG_COMP;
    if (is_alt)
        sflags |= PSI_SECT_FLAG_ALT;
    if (sct->flags & PSI_FLAG_CRC_DATA)
        sflags |= PSI_SECT_FLAG_CRC;

    pce_set_u16_be(hdr, 0, (uint16_t) phys_c);
    hdr[2] = (uint8_t) phys_h;
    hdr[3] = sct->s;
    pce_set_u16_be(hdr, 4, sct->size);
    hdr[6] = sflags;
    hdr[7] = uniform ? fill_byte : 0;
    if (pce_ciff_write_chunk(ciff, PSI_CHUNK_SECT, hdr, 8))
        return 1;

    if (psi_enc_is_fm(sct->encoding)) {
        const uint8_t n   = psi_derive_mfm_size(sct);
        const int     req = (sct->c != phys_c) || (sct->h != phys_h) || (n > 8u) ||
                        (sct->size != (128u << n)) ||
                        ((sct->flags & (PSI_FLAG_CRC_ID | PSI_FLAG_DEL_DAM | PSI_FLAG_NO_DAM)) != 0) ||
                        (sct->encoding != def_enc);
        if (req) {
            hdr[0] = (uint8_t) (sct->c & 0xffu);
            hdr[1] = sct->h;
            hdr[2] = sct->s;
            hdr[3] = n;
            hdr[4] = (uint8_t) (((sct->flags & PSI_FLAG_CRC_ID) ? PSI_IBM_CRC_ID : 0) |
                                ((sct->flags & PSI_FLAG_CRC_DATA) ? PSI_IBM_CRC_DATA : 0) |
                                ((sct->flags & PSI_FLAG_DEL_DAM) ? PSI_IBM_DEL_DAM : 0) |
                                ((sct->flags & PSI_FLAG_NO_DAM) ? PSI_IBM_NO_DAM : 0));
            hdr[5] = (sct->encoding == PSI_ENC_FM_HD) ? 1u : 0u;
            if (pce_ciff_write_chunk(ciff, PSI_CHUNK_IBMF, hdr, 6))
                return 1;
        }
    } else if (psi_enc_is_mfm(sct->encoding)) {
        const uint8_t n   = psi_derive_mfm_size(sct);
        const int     req = (sct->c != phys_c) || (sct->h != phys_h) || (n > 8u) ||
                        (sct->size != (128u << n)) ||
                        ((sct->flags & (PSI_FLAG_CRC_ID | PSI_FLAG_DEL_DAM | PSI_FLAG_NO_DAM)) != 0) ||
                        (sct->encoding != def_enc);
        if (req) {
            hdr[0] = (uint8_t) (sct->c & 0xffu);
            hdr[1] = sct->h;
            hdr[2] = sct->s;
            hdr[3] = n;
            hdr[4] = (uint8_t) (((sct->flags & PSI_FLAG_CRC_ID) ? PSI_IBM_CRC_ID : 0) |
                                ((sct->flags & PSI_FLAG_CRC_DATA) ? PSI_IBM_CRC_DATA : 0) |
                                ((sct->flags & PSI_FLAG_DEL_DAM) ? PSI_IBM_DEL_DAM : 0) |
                                ((sct->flags & PSI_FLAG_NO_DAM) ? PSI_IBM_NO_DAM : 0));
            if (sct->encoding == PSI_ENC_MFM_HD)
                hdr[5] = 1u;
            else if (sct->encoding == PSI_ENC_MFM_ED)
                hdr[5] = 2u;
            else
                hdr[5] = 0u;
            if (pce_ciff_write_chunk(ciff, PSI_CHUNK_IBMM, hdr, 6))
                return 1;
        }
    } else if (sct->encoding == PSI_ENC_GCR) {
        pce_set_u16_be(hdr, 0, sct->c);
        hdr[2] = sct->h;
        hdr[3] = sct->s;
        hdr[4] = sct->have_gcr_format ? sct->gcr_format : 0;
        hdr[5] = (uint8_t) (((sct->flags & PSI_FLAG_CRC_ID) ? PSI_IBM_CRC_ID : 0) |
                            ((sct->flags & PSI_FLAG_CRC_DATA) ? PSI_IBM_CRC_DATA : 0) |
                            ((sct->flags & PSI_FLAG_NO_DAM) ? 0x04u : 0));
        memset(hdr + 6, 0, 12);
        if (sct->tag_cnt > 0)
            memcpy(hdr + 6, sct->tag, (sct->tag_cnt < 12u) ? sct->tag_cnt : 12u);
        if (pce_ciff_write_chunk(ciff, PSI_CHUNK_MACG, hdr, 18))
            return 1;
    }

    if (sct->position != 0xffffffffu) {
        pce_set_u32_be(hdr, 0, sct->position);
        if (pce_ciff_write_chunk(ciff, PSI_CHUNK_OFFS, hdr, 4))
            return 1;
    }

    if (sct->read_time > 0) {
        pce_set_u32_be(hdr, 0, sct->read_time);
        if (pce_ciff_write_chunk(ciff, PSI_CHUNK_TIME, hdr, 4))
            return 1;
    }

    if (!uniform && sct->size > 0 && sct->data != NULL) {
        if (pce_ciff_write_chunk(ciff, PCE_CHUNK_DATA, sct->data, sct->size))
            return 1;
    }

    if (sct->weak != NULL && sct->size > 0) {
        if (pce_ciff_write_chunk(ciff, PCE_CHUNK_WEAK, sct->weak, sct->size))
            return 1;
    }

    return 0;
}

static void
psi_writeback(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    if (dev == NULL || !dev->writable || drv->writeprot || dev->fp == NULL || !dev->dirty)
        return;

    if (fseek(dev->fp, 0, SEEK_SET) != 0)
        return;

    uint8_t def_enc = dev->default_enc;
    if (def_enc == PSI_ENC_UNKNOWN) {
        for (int c = 0; c < PSI_MAX_CYL && def_enc == PSI_ENC_UNKNOWN; c++) {
            for (int h = 0; h < PSI_MAX_HEAD && def_enc == PSI_ENC_UNKNOWN; h++) {
                if (dev->tracks[c][h].present && dev->tracks[c][h].sct_cnt > 0)
                    def_enc = dev->tracks[c][h].sct[0]->encoding;
            }
        }
    }

    pce_ciff_t ciff;
    pce_ciff_init(&ciff, dev->fp);

    uint8_t hdr[4];
    pce_set_u16_be(hdr, 0, 0);
    pce_set_u16_be(hdr, 2, psi_fmt_from_encoding(def_enc));
    if (pce_ciff_write_chunk(&ciff, PSI_CHUNK_PSI, hdr, 4))
        return;

    if (dev->comment != NULL && dev->comment_size > 0) {
        if (pce_ciff_write_id(&ciff, PCE_CHUNK_TEXT, (uint32_t) dev->comment_size + 2u))
            return;
        const uint8_t nl = 0x0a;
        if (pce_ciff_write(&ciff, &nl, 1) ||
            pce_ciff_write(&ciff, dev->comment, (uint32_t) dev->comment_size) ||
            pce_ciff_write(&ciff, &nl, 1) ||
            pce_ciff_write_crc(&ciff))
            return;
    }

    for (int c = 0; c < PSI_MAX_CYL; c++) {
        for (int h = 0; h < PSI_MAX_HEAD; h++) {
            const psi_trk_t *trk = &dev->tracks[c][h];
            if (!trk->present)
                continue;
            for (uint16_t i = 0; i < trk->sct_cnt; i++) {
                const psi_sct_t *sct = trk->sct[i];
                int              alt = 0;
                while (sct != NULL) {
                    if (psi_save_sector(&ciff, sct, c, h, alt, def_enc))
                        return;
                    sct = sct->next;
                    alt = 1;
                }
            }
        }
    }

    if (pce_ciff_write_chunk(&ciff, PCE_CHUNK_END, NULL, 0))
        return;

    fflush(dev->fp);
    const long end_pos = ftell(dev->fp);
    if (end_pos >= 0)
        pce_file_truncate(dev->fp, (int64_t) end_pos);

    dev->dirty = 0;
}

static int
psi_export_86f(void *priv, const char *fn)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;
    if (dev == NULL)
        return 0;

    /* Temporarily clear export_86f so d86f_export() runs its generic track-table
     * exporter, while building tracks with merged alternate-sector weak masks. */
    const int saved_track = dev->cur_track;
    drv->d86f_handler.export_86f = NULL;
    dev->exporting               = 1;

    const int ret = d86f_export(priv, (char *) fn);

    dev->exporting               = 0;
    drv->d86f_handler.export_86f = psi_export_86f;
    psi_seek(priv, saved_track);
    return ret;
}

void
psi_load(void *priv, char *fn)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev;

    d86f_unregister(drv);

    dev = (psi_t *) calloc(1, sizeof(psi_t));
    if (dev == NULL)
        goto fail;

    if (!drv->read_only) {
        dev->fp = plat_fopen(fn, "rb+");
        if (dev->fp != NULL)
            dev->writable = 1;
    }
    if (dev->fp == NULL) {
        dev->fp       = plat_fopen(fn, "rb");
        dev->writable = 0;
    }
    if (dev->fp == NULL)
        goto fail_dev;

    if (!psi_parse_file(dev))
        goto fail_dev;

    drv->writeprot = dev->writable ? 0 : 1;
    if (drv->writeprot)
        dev->disk_flags |= 0x10u;

    drv->local = dev;

    drv->d86f_handler.disk_flags        = psi_disk_flags;
    drv->d86f_handler.side_flags        = psi_side_flags;
    drv->d86f_handler.writeback         = psi_writeback;
    drv->d86f_handler.set_sector        = psi_set_sector;
    drv->d86f_handler.format_track      = psi_format_track;
    drv->d86f_handler.read_data         = psi_read_data;
    drv->d86f_handler.write_data        = psi_write_data;
    drv->d86f_handler.format_conditions = d86f_valid_bit_rate;
    drv->d86f_handler.extra_bit_cells   = psi_extra_bit_cells;
    drv->d86f_handler.encoded_data      = psi_encoded_data;
    drv->d86f_handler.surface_data      = psi_surface_data;
    drv->d86f_handler.read_revolution   = psi_read_revolution;
    drv->d86f_handler.index_hole_pos    = null_index_hole_pos;
    drv->d86f_handler.get_raw_size      = psi_get_raw_size;
    drv->d86f_handler.export_86f        = psi_export_86f;
    drv->d86f_handler.clock_events      = psi_clock_events;
    drv->d86f_handler.check_crc         = 1;
    d86f_set_version(drv, D86FVER);

    d86f_common_handlers(drv);

    const fdd_format_t ops = {
        .seek       = psi_seek,
        .byteperiod = psi_byteperiod
    };
    fdd_format_set(drv, &ops);

    psi_seek(drv, 0);
    psi_log("PSI: Loaded %s (%d cyls, %d sides, weak=%d)\n",
            fn, dev->max_cyl + 1, dev->sides, dev->has_weak);
    return;

fail_dev:
    psi_free_dev(dev);
fail:
    drv->local = NULL;
    drv->empty = 1;
    memset(drv->image_path, 0, sizeof(drv->image_path));
}

void
psi_close(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    psi_t       *dev = (psi_t *) drv->local;

    if (dev == NULL)
        return;

    if (dev->dirty)
        psi_writeback(drv);

    d86f_unregister(drv);
    drv->fmt.seek       = NULL;
    drv->fmt.byteperiod = NULL;

    psi_free_dev(dev);
    drv->local = NULL;
}

/* Create a new PSI image holding the sectors of a plain IBM-style disk.
   data holds the sectors in IMG order (cylinder, then head, then sector
   number from 1).  Returns 1 on success. */
int
psi_create(const char *fn, const uint8_t *data, const struct disk_size_t *ds)
{
    if ((ds == NULL) || (data == NULL) || (ds->tracks <= 0) || (ds->tracks > PSI_MAX_CYL) ||
        (ds->sides <= 0) || (ds->sides > PSI_MAX_HEAD) || (ds->sectors <= 0) || (ds->sectors > 255) ||
        (ds->sector_len < 0) || (ds->sector_len > 7))
        return 0;

    uint16_t fmt;
    if (ds->encoding) {
        switch (ds->data_rate) {
            case 0:
                fmt = PSI_FORMAT_IBMM_HD;
                break;
            case 3:
                fmt = PSI_FORMAT_IBMM_ED;
                break;
            default:
                fmt = PSI_FORMAT_IBMM_DD;
                break;
        }
    } else
        fmt = (ds->data_rate == 0) ? PSI_FORMAT_IBMF_HD : PSI_FORMAT_IBMF_DD;

    FILE *fp = plat_fopen(fn, "wb");
    if (fp == NULL)
        return 0;

    pce_ciff_t ciff;
    pce_ciff_init(&ciff, fp);

    const uint32_t sct_size = 128u << ds->sector_len;
    uint8_t        hdr[8];
    int            err = 0;

    pce_set_u16_be(hdr, 0, 0);
    pce_set_u16_be(hdr, 2, fmt);
    err = pce_ciff_write_chunk(&ciff, PSI_CHUNK_PSI, hdr, 4);

    const uint8_t *p = data;
    for (int c = 0; !err && (c < ds->tracks); c++) {
        for (int h = 0; !err && (h < ds->sides); h++) {
            for (int s = 1; !err && (s <= ds->sectors); s++, p += sct_size) {
                int uniform = 1;
                for (uint32_t i = 1; i < sct_size; i++) {
                    if (p[i] != p[0]) {
                        uniform = 0;
                        break;
                    }
                }

                pce_set_u16_be(hdr, 0, (uint16_t) c);
                hdr[2] = (uint8_t) h;
                hdr[3] = (uint8_t) s;
                pce_set_u16_be(hdr, 4, (uint16_t) sct_size);
                hdr[6] = uniform ? PSI_SECT_FLAG_COMP : 0;
                hdr[7] = uniform ? p[0] : 0;
                err    = pce_ciff_write_chunk(&ciff, PSI_CHUNK_SECT, hdr, 8);
                if (!err && !uniform)
                    err = pce_ciff_write_chunk(&ciff, PCE_CHUNK_DATA, p, sct_size);
            }
        }
    }

    if (!err)
        err = pce_ciff_write_chunk(&ciff, PCE_CHUNK_END, NULL, 0);

    if (fclose(fp) != 0)
        err = 1;

    return !err;
}
