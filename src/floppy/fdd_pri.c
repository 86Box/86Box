/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the PCE Raw Image (PRI) floppy format.
 *
 * Authors: Hampa Hug <hampa@hampa.ch> (PCE)
 *          86Box Contributors
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/plat.h>
#include <86box/fdd.h>
#include <86box/fdd_86f.h>
#include <86box/fdd_pce_common.h>
#include <86box/fdd_pri.h>
#include <86box/disksizes.h>

#define PRI_CHUNK_PRI  0x50524920u /* "PRI " */
#define PRI_CHUNK_FUZZ 0x46555a5au /* "FUZZ" */
#define PRI_CHUNK_BCLK 0x42434c4bu /* "BCLK" */

#define PRI_MAX_CYL    256
#define PRI_MAX_HEAD   2

typedef struct pri_trk_t {
    uint32_t        size_bits;
    uint32_t        clock;
    uint8_t        *data;
    uint8_t        *weak;
    pce_bclk_evt_t *bclk;
    uint32_t        bclk_cnt;
    uint16_t        side_flags;
    uint8_t         present;
} pri_trk_t;

typedef struct pri_image_t {
    FILE     *fp;
    uint8_t   writable;
    uint8_t   dirty;
    uint8_t   has_weak;
    int       sides;
    int       max_cyl;
    int       track_width;
    int       cur_track;
    uint16_t  disk_flags;
    uint16_t  current_side_flags[2];
    uint32_t  current_size_bits[2];
    uint8_t  *comment;
    size_t    comment_size;
    pri_trk_t tracks[PRI_MAX_CYL][PRI_MAX_HEAD];
    uint8_t   track_data[2][PCE_TRACK_MAX_BYTES];
    uint8_t   track_surface[2][PCE_TRACK_MAX_BYTES];
} pri_image_t;

#ifdef ENABLE_PRI_LOG
int pri_do_log = ENABLE_PRI_LOG;

static void
pri_log(const char *fmt, ...)
{
    va_list ap;

    if (pri_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pri_log(fmt, ...)
#endif

static int
pri_cmp_bclk(const void *a, const void *b)
{
    const pce_bclk_evt_t *ea = (const pce_bclk_evt_t *) a;
    const pce_bclk_evt_t *eb = (const pce_bclk_evt_t *) b;
    if (ea->pos < eb->pos)
        return -1;
    if (ea->pos > eb->pos)
        return 1;
    return 0;
}

static void
pri_free_track(pri_trk_t *trk)
{
    free(trk->data);
    free(trk->weak);
    free(trk->bclk);
    memset(trk, 0, sizeof(*trk));
}

static void
pri_free_dev(pri_image_t *dev)
{
    if (dev == NULL)
        return;

    for (int c = 0; c < PRI_MAX_CYL; c++) {
        for (int h = 0; h < PRI_MAX_HEAD; h++)
            pri_free_track(&dev->tracks[c][h]);
    }
    free(dev->comment);
    if (dev->fp != NULL)
        fclose(dev->fp);
    free(dev);
}

static int
pri_add_comment(pri_image_t *dev, const uint8_t *buf, uint32_t size)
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
pri_load_weak_chunk(pce_ciff_t *ciff, pri_trk_t *trk, uint32_t size)
{
    uint8_t buf[8];

    if (trk == NULL || trk->size_bits == 0)
        return 1;

    const size_t byte_len = (trk->size_bits + 7u) >> 3;
    if (trk->weak == NULL) {
        trk->weak = (uint8_t *) calloc(1, byte_len);
        if (trk->weak == NULL)
            return 1;
    }

    const uint32_t cnt = size / 8u;
    for (uint32_t i = 0; i < cnt; i++) {
        if (pce_ciff_read(ciff, buf, 8))
            return 1;

        const uint32_t pos = pce_get_u32_be(buf, 0);
        const uint32_t val = pce_get_u32_be(buf, 4);
        for (unsigned b = 0; b < 32; b++) {
            if (val & (0x80000000u >> b)) {
                const uint32_t bit = (pos + b) % trk->size_bits;
                pce_bit_set(trk->weak, bit, 1);
            }
        }
    }

    return pce_ciff_read_crc(ciff);
}

static int
pri_load_bclk_chunk(pce_ciff_t *ciff, pri_trk_t *trk, uint32_t size)
{
    uint8_t buf[8];

    if (trk == NULL)
        return 1;

    const uint32_t cnt = size / 8u;
    /* More clock events than a track can carry: skip the chunk. */
    if ((cnt > D86F_MAX_CLOCK_EVENTS) || (trk->bclk_cnt > (D86F_MAX_CLOCK_EVENTS - cnt)))
        return pce_ciff_read_crc(ciff);
    if (cnt > 0) {
        pce_bclk_evt_t *tmp = (pce_bclk_evt_t *) realloc(trk->bclk, (trk->bclk_cnt + cnt) * sizeof(pce_bclk_evt_t));
        if (tmp == NULL)
            return 1;
        trk->bclk = tmp;

        for (uint32_t i = 0; i < cnt; i++) {
            if (pce_ciff_read(ciff, buf, 8))
                return 1;
            trk->bclk[trk->bclk_cnt].pos = pce_get_u32_be(buf, 0);
            trk->bclk[trk->bclk_cnt].val = pce_get_u32_be(buf, 4);
            trk->bclk_cnt++;
        }

        qsort(trk->bclk, trk->bclk_cnt, sizeof(pce_bclk_evt_t), pri_cmp_bclk);
    }

    return pce_ciff_read_crc(ciff);
}

static int
pri_parse_file(pri_image_t *dev)
{
    pce_ciff_t ciff;
    uint8_t    hdr[16];
    pri_trk_t *cur_trk = NULL;
    int        saw_end = 0;

    pce_ciff_init(&ciff, dev->fp);

    if (pce_ciff_read_id(&ciff) || ciff.ckid != PRI_CHUNK_PRI || ciff.cksize < 4u)
        return 0;
    if (pce_ciff_read(&ciff, hdr, 4) || pce_get_u16_be(hdr, 0) != 0)
        return 0;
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
                    uint8_t *buf = (uint8_t *) malloc(ciff.cksize);
                    if (buf == NULL)
                        return 0;
                    if (pce_ciff_read(&ciff, buf, ciff.cksize) || pri_add_comment(dev, buf, ciff.cksize)) {
                        free(buf);
                        return 0;
                    }
                    free(buf);
                }
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PCE_CHUNK_TRAK: {
                if (ciff.cksize < 16u)
                    return 0;
                if (pce_ciff_read(&ciff, hdr, 16))
                    return 0;
                const uint32_t c         = pce_get_u32_be(hdr, 0);
                const uint32_t h         = pce_get_u32_be(hdr, 4);
                const uint32_t size_bits = pce_get_u32_be(hdr, 8);
                const uint32_t clock     = pce_get_u32_be(hdr, 12);

                if (c >= PRI_MAX_CYL || h >= PRI_MAX_HEAD || size_bits > PCE_TRACK_MAX_BITS)
                    return 0;

                cur_trk = &dev->tracks[c][h];
                pri_free_track(cur_trk);

                const size_t byte_len = (size_bits + 7u) >> 3;
                if (byte_len > 0) {
                    cur_trk->data = (uint8_t *) calloc(1, byte_len);
                    if (cur_trk->data == NULL)
                        return 0;
                }
                cur_trk->size_bits = size_bits;
                cur_trk->clock     = clock;
                cur_trk->present   = 1;

                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
            }

            case PCE_CHUNK_DATA: {
                if (cur_trk == NULL)
                    return 0;
                const uint32_t byte_len = (cur_trk->size_bits + 7u) >> 3;
                const uint32_t to_read  = (ciff.cksize < byte_len) ? ciff.cksize : byte_len;
                if (to_read > 0 && pce_ciff_read(&ciff, cur_trk->data, to_read))
                    return 0;
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
            }

            case PCE_CHUNK_WEAK:
            case PRI_CHUNK_FUZZ:
                if (pri_load_weak_chunk(&ciff, cur_trk, ciff.cksize))
                    return 0;
                break;

            case PRI_CHUNK_BCLK:
                if (pri_load_bclk_chunk(&ciff, cur_trk, ciff.cksize))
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
    uint8_t  has_weak  = 0;

    for (int c = 0; c < PRI_MAX_CYL; c++) {
        for (int h = 0; h < PRI_MAX_HEAD; h++) {
            pri_trk_t *trk = &dev->tracks[c][h];
            if (!trk->present)
                continue;

            any_track = 1;
            if (h == 1)
                saw_head1 = 1;
            if (c > max_cyl)
                max_cyl = c;
            if (trk->clock > max_clock)
                max_clock = trk->clock;

            const int is_mfm = pce_detect_track_mfm(trk->data, trk->size_bits, trk->clock);
            trk->side_flags  = pce_side_flags_from_clock(trk->clock, trk->size_bits, is_mfm);

            if (trk->weak != NULL) {
                const size_t byte_len = (trk->size_bits + 7u) >> 3;
                int          nonzero  = 0;
                for (size_t i = 0; i < byte_len; i++) {
                    if (trk->weak[i] != 0) {
                        nonzero = 1;
                        break;
                    }
                }
                if (nonzero)
                    has_weak = 1;
                else {
                    free(trk->weak);
                    trk->weak = NULL;
                }
            }
        }
    }

    if (!any_track)
        return 0;

    dev->sides       = saw_head1 ? 2 : 1;
    dev->max_cyl     = max_cyl;
    dev->track_width = (max_cyl > 43) ? 1 : 0;
    dev->has_weak    = has_weak;

    const uint8_t hole = pce_disk_hole_from_clock(max_clock);
    dev->disk_flags    = (uint16_t) (0x1080u | (has_weak ? 1u : 0u) | ((uint16_t) hole << 1) |
                                     ((dev->sides == 2) ? 8u : 0u));

    return 1;
}

static uint16_t
pri_disk_flags(void *priv)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const pri_image_t *dev = (const pri_image_t *) drv->local;
    return dev ? dev->disk_flags : 0;
}

static uint16_t
pri_side_flags(void *priv)
{
    const fdd_drive_t *drv  = (const fdd_drive_t *) priv;
    const pri_image_t *dev  = (const pri_image_t *) drv->local;
    const int          side = fdd_get_head((void *) drv) & 1;

    if (dev == NULL)
        return 0x0a;
    return dev->current_side_flags[side];
}

static uint32_t
pri_get_raw_size(void *priv, int side)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const pri_image_t *dev = (const pri_image_t *) drv->local;

    if (dev == NULL)
        return 100000u;

    side &= 1;
    return dev->current_size_bits[side] ? dev->current_size_bits[side] : 100000u;
}

static int32_t
pri_extra_bit_cells(void *priv, int side)
{
    return (int32_t) pri_get_raw_size(priv, side);
}

static uint16_t *
pri_encoded_data(void *priv, int side)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    return (uint16_t *) dev->track_data[side & 1];
}

static uint16_t *
pri_surface_data(void *priv, int side)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    if (!dev->has_weak)
        return NULL;

    return (uint16_t *) dev->track_surface[side & 1];
}

static uint64_t
pri_byteperiod(void *priv)
{
    fdd_drive_t       *drv         = (fdd_drive_t *) priv;
    const pri_image_t *dev         = (const pri_image_t *) drv->local;
    uint64_t           base_period = d86f_byteperiod(priv);

    if (dev == NULL || fdd_get_turbo(drv) || dev->cur_track < 0 || dev->cur_track >= PRI_MAX_CYL)
        return base_period;

    const int        side = fdd_get_head(drv) & 1;
    const pri_trk_t *trk  = &dev->tracks[dev->cur_track][side];
    if (!trk->present || trk->bclk_cnt == 0)
        return base_period;

    return d86f_clock_scale_period(base_period, trk->bclk, trk->bclk_cnt, d86f_get_track_pos(drv));
}

static uint32_t
pri_clock_events(void *priv, int side, uint32_t *base_hz, const d86f_clock_evt_t **evts)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const pri_image_t *dev = (const pri_image_t *) drv->local;

    *base_hz = 0;
    *evts    = NULL;

    if (dev == NULL || dev->cur_track < 0 || dev->cur_track >= PRI_MAX_CYL)
        return 0;

    const pri_trk_t *trk = &dev->tracks[dev->cur_track][side & 1];
    if (!trk->present)
        return 0;

    *base_hz = trk->clock;
    *evts    = trk->bclk;
    return trk->bclk_cnt;
}

static void
pri_load_side(pri_image_t *dev, int side)
{
    memset(dev->track_data[side], 0, sizeof(dev->track_data[side]));
    memset(dev->track_surface[side], 0, sizeof(dev->track_surface[side]));

    if (dev->cur_track >= 0 && dev->cur_track < PRI_MAX_CYL && dev->tracks[dev->cur_track][side].present) {
        const pri_trk_t *trk      = &dev->tracks[dev->cur_track][side];
        const size_t     byte_len = (trk->size_bits + 7u) >> 3;

        if (trk->data != NULL && byte_len > 0)
            memcpy(dev->track_data[side], trk->data, byte_len);

        if (trk->weak != NULL && byte_len > 0) {
            memcpy(dev->track_surface[side], trk->weak, byte_len);
            /* Force weak bits to 1 in encoded data so d86f treats them as fuzzy
             * bits (not permanent physical holes) and allows overwriting. */
            for (size_t i = 0; i < byte_len; i++)
                dev->track_data[side][i] |= trk->weak[i];
        }

        dev->current_side_flags[side] = trk->side_flags;
        dev->current_size_bits[side]  = trk->size_bits ? trk->size_bits : pce_default_track_bits(trk->side_flags);
    } else {
        const uint8_t hole = (uint8_t) ((dev->disk_flags >> 1) & 3u);
        uint16_t      sf   = 0x0au;
        if (hole == 1)
            sf = 0x08u;
        else if (hole == 2)
            sf = 0x0bu;
        dev->current_side_flags[side] = sf;
        dev->current_size_bits[side]  = pce_default_track_bits(sf);
    }
}

static void
pri_seek(void *priv, int track)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    if (dev == NULL)
        return;

    if (!dev->track_width && fdd_doublestep_40(drv))
        track /= 2;
    if (track < 0)
        track = 0;

    dev->cur_track = track;
    d86f_set_cur_track(drv, track);

    pri_load_side(dev, 0);
    pri_load_side(dev, 1);
}

static void
pri_write_data(void *priv, UNUSED(int side), UNUSED(uint16_t pos), UNUSED(uint8_t data))
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    if (dev == NULL || !dev->writable || drv->writeprot)
        return;

    dev->dirty = 1;
}

static int
pri_format_track(void *priv, int side, UNUSED(const d86f_format_id_t *ids), UNUSED(uint16_t count), UNUSED(uint8_t fill))
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    if (dev == NULL || !dev->writable || drv->writeprot)
        return 0;

    side &= 1;
    if (dev->cur_track < 0 || dev->cur_track >= PRI_MAX_CYL)
        return 0;

    pri_trk_t *trk = &dev->tracks[dev->cur_track][side];
    if (trk->data != NULL && trk->size_bits > 0) {
        if (side == 1 && dev->sides < 2) {
            dev->sides = 2;
            dev->disk_flags |= 8u;
        }
        if (dev->cur_track > dev->max_cyl)
            dev->max_cyl = dev->cur_track;
        trk->present = 1;
    }
    dev->dirty = 1;
    return 1;
}

static void
pri_format(void *priv, int side, int rate, uint8_t fill)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    if (dev == NULL || !dev->writable || drv->writeprot) {
        d86f_proxy_format(priv, side, rate, fill);
        return;
    }

    side &= 1;
    if (dev->cur_track >= 0 && dev->cur_track < PRI_MAX_CYL) {
        if (side == 1 && dev->sides < 2) {
            dev->sides = 2;
            dev->disk_flags |= 8u;
        }
        if (dev->cur_track > dev->max_cyl)
            dev->max_cyl = dev->cur_track;
        const int    is_mfm   = drv->ctrl->is_mfm(drv->ctrl_priv);
        const int    bit_rate = drv->ctrl->get_bit_rate(drv->ctrl_priv);
        const int    rpm      = fdd_getrpm(&drives[drv->ctrl->real_drive(drv->ctrl_priv, drv->id)]);
        const uint16_t sf     = (uint16_t) ((bit_rate & 7) | (is_mfm ? 0x08 : 0x00) | (rpm == 360 ? 0x20 : 0x00));
        const uint32_t bits   = pce_default_track_bits(sf);

        uint32_t clock = 500000u;
        switch (bit_rate & 7) {
            case 0:
                clock = 1000000u;
                break;
            case 1:
                clock = 600000u;
                break;
            case 2:
                clock = 500000u;
                break;
            case 3:
                clock = 2000000u;
                break;
            case 5:
                clock = 4000000u;
                break;
            default:
                clock = 500000u;
                break;
        }
        if (!is_mfm)
            clock /= 2u;

        pri_trk_t *trk = &dev->tracks[dev->cur_track][side];
        pri_free_track(trk);
        trk->size_bits  = bits;
        trk->clock      = clock;
        trk->side_flags = sf;
        trk->data       = (uint8_t *) calloc(1, (bits + 7u) >> 3);
        trk->present    = (trk->data != NULL) ? 1 : 0;

        dev->current_side_flags[side] = sf;
        dev->current_size_bits[side]  = bits;
        memset(dev->track_data[side], 0, sizeof(dev->track_data[side]));
        memset(dev->track_surface[side], 0, sizeof(dev->track_surface[side]));
        dev->dirty = 1;
    }

    d86f_proxy_format(priv, side, rate, fill);
}

static int
pri_save_weak(pce_ciff_t *ciff, const pri_trk_t *trk)
{
    if (trk->weak == NULL || trk->size_bits == 0)
        return 0;

    uint32_t count = 0;
    for (uint32_t pos = 0; pos < trk->size_bits;) {
        if (pce_bit_get(trk->weak, pos)) {
            count++;
            pos += 32u;
        } else {
            pos++;
        }
    }
    if (count == 0)
        return 0;

    if (pce_ciff_write_id(ciff, PCE_CHUNK_WEAK, count * 8u))
        return 1;

    uint8_t buf[8];
    for (uint32_t pos = 0; pos < trk->size_bits;) {
        if (pce_bit_get(trk->weak, pos)) {
            uint32_t mask = 0;
            for (unsigned b = 0; b < 32u && (pos + b) < trk->size_bits; b++) {
                if (pce_bit_get(trk->weak, pos + b))
                    mask |= (0x80000000u >> b);
            }
            pce_set_u32_be(buf, 0, pos);
            pce_set_u32_be(buf, 4, mask);
            if (pce_ciff_write(ciff, buf, 8))
                return 1;
            pos += 32u;
        } else {
            pos++;
        }
    }

    return pce_ciff_write_crc(ciff);
}

static int
pri_save_bclk(pce_ciff_t *ciff, const pri_trk_t *trk)
{
    if (trk->bclk == NULL || trk->bclk_cnt == 0)
        return 0;

    if (pce_ciff_write_id(ciff, PRI_CHUNK_BCLK, trk->bclk_cnt * 8u))
        return 1;

    uint8_t buf[8];
    for (uint32_t i = 0; i < trk->bclk_cnt; i++) {
        pce_set_u32_be(buf, 0, trk->bclk[i].pos);
        pce_set_u32_be(buf, 4, trk->bclk[i].val);
        if (pce_ciff_write(ciff, buf, 8))
            return 1;
    }

    return pce_ciff_write_crc(ciff);
}

static void
pri_writeback(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    if (dev == NULL || !dev->writable || drv->writeprot || dev->fp == NULL || !dev->dirty)
        return;

    /* Sync live track buffers back into the track table before serializing. */
    if (dev->cur_track >= 0 && dev->cur_track < PRI_MAX_CYL) {
        for (int side = 0; side < PRI_MAX_HEAD; side++) {
            pri_trk_t *trk = &dev->tracks[dev->cur_track][side];
            if (!trk->present)
                continue;

            const uint32_t bits     = dev->current_size_bits[side];
            const size_t   byte_len = (bits + 7u) >> 3;
            if (bits != trk->size_bits || trk->data == NULL) {
                uint8_t *nd = (uint8_t *) realloc(trk->data, byte_len ? byte_len : 1);
                if (nd != NULL) {
                    trk->data      = nd;
                    trk->size_bits = bits;
                }
            }
            if (trk->data != NULL && byte_len > 0) {
                if (dev->has_weak && trk->weak != NULL) {
                    for (size_t i = 0; i < byte_len; i++) {
                        const uint8_t keep = trk->weak[i] & dev->track_surface[side][i];
                        trk->data[i]       = (uint8_t) ((dev->track_data[side][i] & ~keep) | (trk->data[i] & keep));
                    }
                } else {
                    memcpy(trk->data, dev->track_data[side], byte_len);
                }
            }

            if (dev->has_weak) {
                int any_weak = 0;
                for (size_t i = 0; i < byte_len; i++) {
                    if (dev->track_surface[side][i] != 0) {
                        any_weak = 1;
                        break;
                    }
                }
                if (any_weak) {
                    uint8_t *nw = (uint8_t *) realloc(trk->weak, byte_len);
                    if (nw != NULL) {
                        trk->weak = nw;
                        memcpy(trk->weak, dev->track_surface[side], byte_len);
                    }
                } else {
                    free(trk->weak);
                    trk->weak = NULL;
                }
            }
        }
    }

    if (fseek(dev->fp, 0, SEEK_SET) != 0)
        return;

    pce_ciff_t ciff;
    pce_ciff_init(&ciff, dev->fp);

    uint8_t hdr[16] = { 0 };
    if (pce_ciff_write_chunk(&ciff, PRI_CHUNK_PRI, hdr, 4))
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

    for (int c = 0; c < PRI_MAX_CYL; c++) {
        for (int h = 0; h < PRI_MAX_HEAD; h++) {
            const pri_trk_t *trk = &dev->tracks[c][h];
            if (!trk->present)
                continue;

            pce_set_u32_be(hdr, 0, (uint32_t) c);
            pce_set_u32_be(hdr, 4, (uint32_t) h);
            pce_set_u32_be(hdr, 8, trk->size_bits);
            pce_set_u32_be(hdr, 12, trk->clock);
            if (pce_ciff_write_chunk(&ciff, PCE_CHUNK_TRAK, hdr, 16))
                return;

            if (trk->size_bits > 0 && trk->data != NULL) {
                const uint32_t byte_len = (trk->size_bits + 7u) >> 3;
                if (pce_ciff_write_chunk(&ciff, PCE_CHUNK_DATA, trk->data, byte_len))
                    return;
            }

            if (pri_save_weak(&ciff, trk) || pri_save_bclk(&ciff, trk))
                return;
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

void
pri_load(void *priv, char *fn)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev;

    d86f_unregister(drv);

    dev = (pri_image_t *) calloc(1, sizeof(pri_image_t));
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

    if (!pri_parse_file(dev))
        goto fail_dev;

    drv->writeprot = dev->writable ? 0 : 1;
    if (drv->writeprot)
        dev->disk_flags |= 0x10u;

    drv->local = dev;

    drv->d86f_handler.disk_flags        = pri_disk_flags;
    drv->d86f_handler.side_flags        = pri_side_flags;
    drv->d86f_handler.writeback         = pri_writeback;
    drv->d86f_handler.set_sector        = null_set_sector;
    drv->d86f_handler.format_track      = pri_format_track;
    drv->d86f_handler.read_data         = NULL;
    drv->d86f_handler.write_data        = pri_write_data;
    drv->d86f_handler.format_conditions = d86f_valid_bit_rate;
    drv->d86f_handler.extra_bit_cells   = pri_extra_bit_cells;
    drv->d86f_handler.encoded_data      = pri_encoded_data;
    drv->d86f_handler.surface_data      = pri_surface_data;
    drv->d86f_handler.read_revolution   = common_read_revolution;
    drv->d86f_handler.index_hole_pos    = null_index_hole_pos;
    drv->d86f_handler.get_raw_size      = pri_get_raw_size;
    drv->d86f_handler.export_86f        = NULL;
    drv->d86f_handler.clock_events      = pri_clock_events;
    drv->d86f_handler.check_crc         = 1;
    d86f_set_version(drv, D86FVER);

    d86f_common_handlers(drv);

    const fdd_format_t ops = {
        .seek       = pri_seek,
        .format     = pri_format,
        .byteperiod = pri_byteperiod
    };
    fdd_format_set(drv, &ops);

    pri_seek(drv, 0);
    pri_log("PRI: Loaded %s (%d cyls, %d sides, weak=%d)\n",
            fn, dev->max_cyl + 1, dev->sides, dev->has_weak);
    return;

fail_dev:
    pri_free_dev(dev);
fail:
    drv->local = NULL;
    drv->empty = 1;
    memset(drv->image_path, 0, sizeof(drv->image_path));
}

void
pri_close(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pri_image_t *dev = (pri_image_t *) drv->local;

    if (dev == NULL)
        return;

    if (dev->dirty)
        pri_writeback(drv);

    d86f_unregister(drv);
    drv->fmt.seek       = NULL;
    drv->fmt.format     = NULL;
    drv->fmt.byteperiod = NULL;

    pri_free_dev(dev);
    drv->local = NULL;
}

/* Track encoder for pri_create(): writes data bytes and address marks as
   FM or MFM bit cells, most significant cell first. */
typedef struct pri_enc_t {
    uint8_t *buf;
    uint32_t max_bits;
    uint32_t pos;
    uint8_t  last_bit;
    uint8_t  is_mfm;
} pri_enc_t;

static void
pri_enc_raw(pri_enc_t *enc, uint16_t cells, uint8_t last_bit)
{
    enc->pos      = pce_bits_write(enc->buf, enc->max_bits, enc->pos, cells, 16u);
    enc->last_bit = last_bit;
}

static void
pri_enc_byte(pri_enc_t *enc, uint8_t val)
{
    uint32_t cells = 0;

    for (int i = 7; i >= 0; i--) {
        const uint8_t d = (uint8_t) ((val >> i) & 1u);
        const uint8_t c = enc->is_mfm ? ((!d && !enc->last_bit) ? 1u : 0u) : 1u;
        cells           = (cells << 2) | ((uint32_t) c << 1) | d;
        enc->last_bit   = d;
    }
    enc->pos = pce_bits_write(enc->buf, enc->max_bits, enc->pos, cells, 16u);
}

static void
pri_enc_fill(pri_enc_t *enc, uint8_t val, uint32_t cnt)
{
    while (cnt-- > 0)
        pri_enc_byte(enc, val);
}

/* Writes an address mark (sync bytes, then the mark byte); in MFM, the
   mark byte follows three A1 (or C2 for the index mark) syncs. */
static uint16_t
pri_enc_mark(pri_enc_t *enc, uint8_t mark)
{
    uint8_t  crc_buf[4];
    uint16_t crc = 0xffffu;

    if (enc->is_mfm) {
        pri_enc_fill(enc, 0x00, 12);
        for (int i = 0; i < 3; i++) {
            if (mark == 0xfc)
                pri_enc_raw(enc, 0x5224u, 0); /* C2, missing clock */
            else
                pri_enc_raw(enc, 0x4489u, 1); /* A1, missing clock */
        }
        pri_enc_byte(enc, mark);
        memset(crc_buf, 0xa1, 3);
        crc_buf[3] = mark;
        crc        = pce_crc16_ccitt(crc, crc_buf, 4);
    } else {
        /* FM marks use the C7 clock pattern (D7 for the index mark). */
        const uint8_t clk   = (mark == 0xfc) ? 0xd7u : 0xc7u;
        uint32_t      cells = 0;

        pri_enc_fill(enc, 0x00, 6);
        for (int i = 7; i >= 0; i--)
            cells = (cells << 2) | ((uint32_t) ((clk >> i) & 1u) << 1) | ((mark >> i) & 1u);
        pri_enc_raw(enc, (uint16_t) cells, mark & 1u);
        crc = pce_crc16_ccitt(crc, &mark, 1);
    }

    return crc;
}

static void
pri_enc_crc(pri_enc_t *enc, uint16_t crc)
{
    pri_enc_byte(enc, (uint8_t) (crc >> 8));
    pri_enc_byte(enc, (uint8_t) (crc & 0xffu));
}

/* Create a new PRI image holding an IBM-style formatted disk with the given
   sector contents.  data holds the sectors in IMG order (cylinder, then head,
   then sector number from 1).  Returns 1 on success. */
int
pri_create(const char *fn, const uint8_t *data, const struct disk_size_t *ds)
{
    if ((ds == NULL) || (data == NULL) || (ds->tracks <= 0) || (ds->tracks > PRI_MAX_CYL) ||
        (ds->sides <= 0) || (ds->sides > PRI_MAX_HEAD) || (ds->sectors <= 0) || (ds->sectors > 255) ||
        (ds->sector_len < 0) || (ds->sector_len > 7))
        return 0;

    const int      is_mfm     = !!ds->encoding;
    const uint16_t side_flags = (uint16_t) ((ds->data_rate & 7) | (is_mfm ? 0x08u : 0x00u) |
                                            (ds->rpm ? 0x20u : 0x00u));
    const uint32_t bits       = pce_default_track_bits(side_flags);
    const uint32_t trk_bytes  = bits / 16u;
    const uint32_t sct_size   = 128u << ds->sector_len;

    uint32_t clock;
    switch (ds->data_rate & 7) {
        case 0:
            clock = 1000000u;
            break;
        case 1:
            clock = 600000u;
            break;
        case 3:
            clock = 2000000u;
            break;
        case 5:
            clock = 4000000u;
            break;
        default:
            clock = 500000u;
            break;
    }
    if (!is_mfm)
        clock /= 2u;

    /* IBM System 34 (MFM) / System 3740 (FM) layout.  The gap 3 length is
       the standard one, shrunk as needed so the sectors fit the track; if
       they still do not fit, the index mark and gap 4a are left out. */
    const uint32_t sync      = is_mfm ? 12u : 6u;
    const uint32_t mark_len  = is_mfm ? 4u : 1u;
    const uint32_t gap2      = is_mfm ? 22u : 11u;
    const uint32_t sct_ovh   = (2u * (sync + mark_len)) + 4u + 2u + gap2 + sct_size + 2u;
    uint32_t       gap4a     = is_mfm ? 80u : 40u;
    uint32_t       gap1      = is_mfm ? 50u : 26u;
    int            index_am  = 1;
    uint32_t       gap3_max;

    if (ds->sector_len >= 3)
        gap3_max = 0x74;
    else if (is_mfm && (ds->data_rate == 0) && !ds->rpm && (ds->sectors == 18))
        gap3_max = 0x6c;
    else
        gap3_max = is_mfm ? 0x54 : 0x1b;

    uint32_t pre  = gap4a + sync + mark_len + gap1;
    uint32_t used = pre + (uint32_t) ds->sectors * sct_ovh;
    if (used + (uint32_t) ds->sectors > trk_bytes) {
        index_am = 0;
        gap4a    = 0;
        gap1     = is_mfm ? 32u : 16u;
        pre      = gap1;
        used     = pre + (uint32_t) ds->sectors * sct_ovh;
        if (used + (uint32_t) ds->sectors > trk_bytes)
            return 0;
    }

    uint32_t gap3 = (trk_bytes - used) / (uint32_t) ds->sectors;
    if (gap3 > gap3_max)
        gap3 = gap3_max;

    const uint8_t gap_byte = is_mfm ? 0x4e : 0xff;
    const size_t  byte_len = (bits + 7u) >> 3;
    uint8_t      *trk      = (uint8_t *) malloc(byte_len);
    if (trk == NULL)
        return 0;

    FILE *fp = plat_fopen(fn, "wb");
    if (fp == NULL) {
        free(trk);
        return 0;
    }

    pce_ciff_t ciff;
    pce_ciff_init(&ciff, fp);

    uint8_t hdr[16] = { 0 };
    int     err     = pce_ciff_write_chunk(&ciff, PRI_CHUNK_PRI, hdr, 4);

    const uint8_t *p = data;
    for (int c = 0; !err && (c < ds->tracks); c++) {
        for (int h = 0; !err && (h < ds->sides); h++) {
            pri_enc_t enc = { .buf = trk, .max_bits = bits, .pos = 0, .last_bit = 0, .is_mfm = (uint8_t) is_mfm };
            uint16_t  crc;

            memset(trk, 0, byte_len);

            pri_enc_fill(&enc, gap_byte, gap4a);
            if (index_am)
                (void) pri_enc_mark(&enc, 0xfc);
            pri_enc_fill(&enc, gap_byte, gap1);

            for (int s = 1; s <= ds->sectors; s++, p += sct_size) {
                const uint8_t id[4] = { (uint8_t) c, (uint8_t) h, (uint8_t) s, (uint8_t) ds->sector_len };

                crc = pri_enc_mark(&enc, 0xfe);
                for (int i = 0; i < 4; i++)
                    pri_enc_byte(&enc, id[i]);
                pri_enc_crc(&enc, pce_crc16_ccitt(crc, id, 4));
                pri_enc_fill(&enc, gap_byte, gap2);

                crc = pri_enc_mark(&enc, 0xfb);
                for (uint32_t i = 0; i < sct_size; i++)
                    pri_enc_byte(&enc, p[i]);
                pri_enc_crc(&enc, pce_crc16_ccitt(crc, p, sct_size));
                pri_enc_fill(&enc, gap_byte, gap3);
            }

            /* Gap 4b up to the index; a partial last byte keeps its cells. */
            while (enc.pos < bits)
                pri_enc_byte(&enc, gap_byte);

            pce_set_u32_be(hdr, 0, (uint32_t) c);
            pce_set_u32_be(hdr, 4, (uint32_t) h);
            pce_set_u32_be(hdr, 8, bits);
            pce_set_u32_be(hdr, 12, clock);
            err = pce_ciff_write_chunk(&ciff, PCE_CHUNK_TRAK, hdr, 16);
            if (!err)
                err = pce_ciff_write_chunk(&ciff, PCE_CHUNK_DATA, trk, (uint32_t) byte_len);
        }
    }

    if (!err)
        err = pce_ciff_write_chunk(&ciff, PCE_CHUNK_END, NULL, 0);

    if (fclose(fp) != 0)
        err = 1;
    free(trk);

    return !err;
}
