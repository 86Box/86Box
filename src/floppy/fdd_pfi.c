/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the PCE Flux Image (PFI) floppy format and
 *          internal PFI-to-86F converter.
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
#include <86box/fdd_pfi.h>

#define PFI_CHUNK_PFI  0x50464920u /* "PFI " */
#define PFI_CHUNK_INDX 0x494e4458u /* "INDX" */

#define PFI_MAX_REVS   5

struct pfi_raw_trk_t {
    uint32_t  clock;
    uint32_t *pulse;
    uint32_t  pulse_cnt;
    uint32_t  pulse_cap;
    uint32_t *index;
    uint32_t  index_cnt;
    uint32_t  index_cap;
    uint8_t   present;
    uint8_t   failed; /* A lazy source couldn't supply or decode it */
};

typedef struct pfi_dec_rev_t {
    uint8_t        *data;
    uint8_t        *weak;
#ifdef PHYSICAL_STORAGE
    uint8_t        *phase; /* Two signed residuals per byte, biased by seven. */
#endif
    uint32_t        size_bits;
    pce_bclk_evt_t *bclk;
    uint32_t        bclk_cnt;
} pfi_dec_rev_t;

typedef struct pfi_dec_trk_t {
    pfi_dec_rev_t revs[PFI_MAX_REVS];
    uint32_t      rev_cnt;
    uint32_t      cur_rev;
    uint16_t      side_flags;
    uint32_t      bit_rate;
    uint8_t       decoded;
    uint8_t       has_weak;
} pfi_dec_trk_t;

typedef struct pfi_dec_buf_t {
    uint32_t  cnt;
    uint32_t  max;
    uint32_t  index;
    uint8_t  *buf;
    uint8_t  *weak;
    uint32_t *clk;
#ifdef PHYSICAL_STORAGE
    uint8_t  *phase;
#endif
} pfi_dec_buf_t;

typedef struct pfi_img_t {
    pfi_raw_trk_t raw[PFI_MAX_CYL][PFI_MAX_HEAD];
    pfi_dec_trk_t dec[PFI_MAX_CYL][PFI_MAX_HEAD];
    uint8_t      *comment;
    size_t        comment_size;
    int           sides;
    int           max_cyl;
    int           track_width;
    uint8_t       has_weak;
    uint32_t      max_clock; /* Highest rate of a track with good ID fields */
    uint32_t      any_clock; /* Highest rate of any track */
    uint16_t      disk_flags;
    /* Lazy flux source (KryoFlux, SCP): pulses are fetched per track on
       first use and dropped once the track is decoded. */
    pfi_flux_src_t src;
    int            src_step; /* Source cylinder = cylinder * src_step */
} pfi_img_t;

typedef struct pfi_t {
    FILE     *fp;
    pfi_img_t img;
    int       cur_track;
    uint16_t  current_side_flags[2];
    uint32_t  current_size_bits[2];
    uint8_t   track_data[2][PCE_TRACK_MAX_BYTES];
    uint8_t   track_surface[2][PCE_TRACK_MAX_BYTES];
} pfi_t;

#ifdef ENABLE_PFI_LOG
int pfi_do_log = ENABLE_PFI_LOG;

static void
pfi_log(const char *fmt, ...)
{
    va_list ap;

    if (pfi_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pfi_log(fmt, ...)
#endif

static void
pfi_dec_buf_init(pfi_dec_buf_t *b)
{
    memset(b, 0, sizeof(*b));
}

static void
pfi_dec_buf_free(pfi_dec_buf_t *b)
{
    free(b->buf);
    free(b->weak);
    free(b->clk);
#ifdef PHYSICAL_STORAGE
    free(b->phase);
#endif
    memset(b, 0, sizeof(*b));
}

static int
pfi_dec_buf_reserve(pfi_dec_buf_t *b, uint32_t cnt)
{
    if ((b->cnt + cnt) <= b->max)
        return 0;

    uint32_t max = (b->max < 4096u) ? 4096u : b->max;
    while ((b->cnt + cnt) > max) {
        if (max > 0x40000000u)
            return 1;
        max *= 2u;
    }

    const size_t bytes = (max + 7u) >> 3;
    uint8_t     *nb    = (uint8_t *) realloc(b->buf, bytes);
    if (nb == NULL)
        return 1;
    b->buf = nb;

    uint8_t *nw = (uint8_t *) realloc(b->weak, bytes);
    if (nw == NULL)
        return 1;
    b->weak = nw;

    uint32_t *nc = (uint32_t *) realloc(b->clk, max * sizeof(uint32_t));
    if (nc == NULL)
        return 1;
    b->clk = nc;
#ifdef PHYSICAL_STORAGE
    uint8_t *np = (uint8_t *) realloc(b->phase, max / 2u);
    if (np == NULL)
        return 1;
    b->phase = np;
#endif

    b->max = max;
    return 0;
}

static int
pfi_dec_buf_add_bit(pfi_dec_buf_t *b, int val, int weak, uint32_t clk)
{
    if (pfi_dec_buf_reserve(b, 1u))
        return 1;

    pce_bit_set(b->buf, b->cnt, val);
    pce_bit_set(b->weak, b->cnt, weak);
    b->clk[b->cnt] = clk;
#ifdef PHYSICAL_STORAGE
    if (!(b->cnt & 1u))
        b->phase[b->cnt >> 1] = 0x77;
#endif
    b->cnt++;
    return 0;
}

static void
pfi_raw_trk_free(pfi_raw_trk_t *trk)
{
    free(trk->pulse);
    free(trk->index);
    memset(trk, 0, sizeof(*trk));
}

/* Drop the pulses but keep the track's presence. */
static void
pfi_raw_drop(pfi_raw_trk_t *trk)
{
    free(trk->pulse);
    free(trk->index);
    trk->pulse     = NULL;
    trk->index     = NULL;
    trk->pulse_cnt = trk->pulse_cap = 0;
    trk->index_cnt = trk->index_cap = 0;
}

static void
pfi_dec_trk_free(pfi_dec_trk_t *trk)
{
    for (uint32_t i = 0; i < trk->rev_cnt; i++) {
        free(trk->revs[i].data);
        free(trk->revs[i].weak);
        free(trk->revs[i].bclk);
#ifdef PHYSICAL_STORAGE
        free(trk->revs[i].phase);
#endif
    }
    memset(trk, 0, sizeof(*trk));
}

static void
pfi_img_free(pfi_img_t *img)
{
    for (int c = 0; c < PFI_MAX_CYL; c++) {
        for (int h = 0; h < PFI_MAX_HEAD; h++) {
            pfi_raw_trk_free(&img->raw[c][h]);
            pfi_dec_trk_free(&img->dec[c][h]);
        }
    }
    free(img->comment);
    if (img->src.close != NULL)
        img->src.close(img->src.priv);
    memset(img, 0, sizeof(*img));
}

void
pfi_raw_set_clock(pfi_raw_trk_t *trk, uint32_t clock)
{
    trk->clock = clock;
}

int
pfi_raw_add_pulse(pfi_raw_trk_t *trk, uint32_t val)
{
    if (trk->pulse_cnt >= trk->pulse_cap) {
        const uint32_t cap = (trk->pulse_cap < 4096u) ? 4096u : (trk->pulse_cap * 2u);
        uint32_t      *tmp = (uint32_t *) realloc(trk->pulse, cap * sizeof(uint32_t));
        if (tmp == NULL)
            return 1;
        trk->pulse     = tmp;
        trk->pulse_cap = cap;
    }
    trk->pulse[trk->pulse_cnt++] = val;
    return 0;
}

int
pfi_raw_add_index(pfi_raw_trk_t *trk, uint32_t clk)
{
    if (trk->index_cnt >= trk->index_cap) {
        const uint32_t cap = (trk->index_cap < 16u) ? 16u : (trk->index_cap * 2u);
        uint32_t      *tmp = (uint32_t *) realloc(trk->index, cap * sizeof(uint32_t));
        if (tmp == NULL)
            return 1;
        trk->index     = tmp;
        trk->index_cap = cap;
    }
    trk->index[trk->index_cnt++] = clk;
    return 0;
}

static int
pfi_add_comment(pfi_img_t *img, const uint8_t *buf, uint32_t size)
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
    if ((n >= PCE_MAX_TEXT_SIZE) || (img->comment_size >= (PCE_MAX_TEXT_SIZE - n)))
        return 0;

    const size_t extra = (img->comment_size > 0) ? 1u : 0u;
    uint8_t     *tmp   = (uint8_t *) realloc(img->comment, img->comment_size + extra + n);
    if (tmp == NULL)
        return 1;

    if (extra)
        tmp[img->comment_size++] = 0x0a;
    memcpy(tmp + img->comment_size, buf + i, n);
    img->comment_size += n;
    img->comment = tmp;
    return 0;
}

static int pfi_img_finish(pfi_img_t *img);

static int
pfi_parse_stream(FILE *fp, pfi_img_t *img)
{
    pce_ciff_t     ciff;
    uint8_t        hdr[12];
    pfi_raw_trk_t *cur_trk = NULL;
    int            saw_end = 0;

    pce_ciff_init(&ciff, fp);

    if (pce_ciff_read_id(&ciff) || ciff.ckid != PFI_CHUNK_PFI || ciff.cksize < 4u)
        return 0;
    if (pce_ciff_read(&ciff, hdr, 4) || pce_get_u32_be(hdr, 0) != 0)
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
                    if (pce_ciff_read(&ciff, buf, ciff.cksize) || pfi_add_comment(img, buf, ciff.cksize)) {
                        free(buf);
                        return 0;
                    }
                    free(buf);
                }
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;

            case PCE_CHUNK_TRAK: {
                if (ciff.cksize < 12u)
                    return 0;
                if (pce_ciff_read(&ciff, hdr, 12))
                    return 0;
                const uint32_t c     = pce_get_u32_be(hdr, 0);
                const uint32_t h     = pce_get_u32_be(hdr, 4);
                const uint32_t clock = pce_get_u32_be(hdr, 8);
                if (c >= PFI_MAX_CYL || h >= PFI_MAX_HEAD || clock == 0)
                    return 0;

                cur_trk = &img->raw[c][h];
                pfi_raw_trk_free(cur_trk);
                cur_trk->clock   = clock;
                cur_trk->present = 1;

                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
            }

            case PFI_CHUNK_INDX: {
                if (cur_trk == NULL)
                    return 0;
                uint8_t buf[4];
                while (ciff.size >= 4u) {
                    if (pce_ciff_read(&ciff, buf, 4) || pfi_raw_add_index(cur_trk, pce_get_u32_be(buf, 0)))
                        return 0;
                }
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
            }

            case PCE_CHUNK_DATA: {
                if (cur_trk == NULL)
                    return 0;
                const uint32_t size = ciff.cksize;
                if (size > PCE_MAX_PFI_DATA)
                    return 0;
                uint8_t       *buf  = (uint8_t *) malloc(size ? size : 1u);
                if (buf == NULL)
                    return 0;
                if (size > 0 && pce_ciff_read(&ciff, buf, size)) {
                    free(buf);
                    return 0;
                }
                if (pce_ciff_read_crc(&ciff)) {
                    free(buf);
                    return 0;
                }

                uint32_t pos = 0;
                while (pos < size) {
                    const uint8_t cnt = buf[pos++];
                    uint32_t      val = 0;
                    int           ok  = 1;

                    if (cnt == 0) {
                        /* 00: invalid. */
                        ok = 0;
                    } else if (cnt < 4u) {
                        /* 01-03: a pulse length in the next cnt + 1 bytes, big endian. */
                        for (uint32_t k = 0; ok && (k <= cnt); k++) {
                            if (pos < size)
                                val = (val << 8) | buf[pos++];
                            else
                                ok = 0;
                        }
                    } else if (cnt < 8u) {
                        /* 04-07: (cnt - 4) is the high byte, the next byte the low byte. */
                        if (pos < size)
                            val = ((uint32_t) (cnt - 4u) << 8) | buf[pos++];
                        else
                            ok = 0;
                    } else {
                        /* 08-FF: the pulse length itself. */
                        val = cnt;
                    }

                    if (!ok || pfi_raw_add_pulse(cur_trk, val)) {
                        free(buf);
                        return 0;
                    }
                }
                free(buf);
                break;
            }

            default:
                if (pce_ciff_read_crc(&ciff))
                    return 0;
                break;
        }
    }

done:
    if (!saw_end)
        return 0;

    return pfi_img_finish(img);
}

static void
pfi_dec_clock_median(pfi_dec_buf_t *bit)
{
    if (bit->cnt == 0)
        return;

    uint32_t v[3] = { bit->clk[0], bit->clk[0], bit->clk[0] };
    uint32_t t[3];

    for (uint32_t i = 0; i < bit->cnt; i++) {
        v[0] = v[1];
        v[1] = v[2];
        v[2] = ((i + 1u) < bit->cnt) ? bit->clk[i + 1u] : v[2];

        for (int j = 0; j < 3; j++) {
            int k = j;
            while (k > 0 && v[j] < t[k - 1]) {
                t[k] = t[k - 1];
                k--;
            }
            t[k] = v[j];
        }
        bit->clk[i] = t[1];
    }
}

static void
pfi_dec_clock_average(pfi_dec_buf_t *bit)
{
    if (bit->cnt == 0)
        return;

    uint32_t v[5] = {
        bit->clk[0],
        bit->clk[0],
        bit->clk[0],
        bit->clk[0],
        (bit->cnt > 1u) ? bit->clk[1] : bit->clk[0]
    };

    for (uint32_t i = 0; i < bit->cnt; i++) {
        v[0] = v[1];
        v[1] = v[2];
        v[2] = v[3];
        v[3] = v[4];
        v[4] = ((i + 2u) < bit->cnt) ? bit->clk[i + 2u] : v[4];

        bit->clk[i] = (v[0] + v[1] + v[2] + v[3] + v[4] + 2u) / 5u;
    }
}

static int
pfi_trk_decode_bits(const pfi_raw_trk_t *trk, pfi_dec_buf_t *dst, uint32_t rate, unsigned rev)
{
    if (trk == NULL || trk->clock == 0 || rate == 0 || trk->pulse_cnt == 0)
        return 1;

    if (rev < 1u)
        rev = 1u;

    const double cell0   = (double) trk->clock / (double) rate;
    const double adjust1 = 0.9995;
    const double adjust2 = 1.0005;
    const double limit1  = 0.9 * cell0;
    const double limit2  = 1.1 * cell0;
    const double phase   = 0.5;

    double   cell    = cell0;
    double   pulse   = 0.0;
    uint8_t  weak    = 0;
    uint32_t cur_clk = 0;
    uint32_t cur_idx = 0;
    unsigned idx     = 0;

    dst->cnt   = 0;
    dst->index = 0;

    for (uint32_t p = 0; p < trk->pulse_cnt; p++) {
        const uint32_t val = trk->pulse[p];
        uint32_t       ofs = 0xffffffffu;

        if (cur_idx < trk->index_cnt) {
            ofs = trk->index[cur_idx] - cur_clk;
            if ((cur_clk + val) > trk->index[cur_idx])
                cur_idx++;
        }
        cur_clk += val;

        if (trk->index_cnt > 0 && ofs < val) {
            idx++;
            if (idx == rev)
                dst->cnt = 0;
            else if (idx == rev + 1u)
                dst->index = dst->cnt;
            else if (idx > rev + 1u)
                break;
        }

        if (val == 0)
            continue;

        pulse += (double) val / cell;

        while (pulse > 1.5) {
            if (pulse < 1.6)
                weak = 3;
            if (pfi_dec_buf_add_bit(dst, 0, weak & 1, (uint32_t) ((double) trk->clock / cell)))
                return 1;
            weak >>= 1;
            pulse -= 1.0;
        }

        if (pulse > 1.4)
            weak = 3;

        if (pfi_dec_buf_add_bit(dst, 1, weak & 1, (uint32_t) ((double) trk->clock / cell)))
            return 1;

        weak >>= 1;
        pulse -= 1.0;

#ifdef PHYSICAL_STORAGE
        /* Save the subcell error before the phase detector feeds it
         * back. The normal clock-event path still carries the slow
         * rate changes. No change to decoded bits or the 86F export. */
        const double err = pulse < -.4375 ? -.4375 : pulse > .4375 ? .4375 : pulse;
        const unsigned value = (unsigned) (err * 16.0 + 7.5);
        const uint32_t pos = dst->cnt - 1;
        const unsigned shift = (pos & 1u) * 4;
        dst->phase[pos >> 1] = (uint8_t) ((dst->phase[pos >> 1] & ~(15u << shift)) | (value << shift));
#endif
        if (pulse < 0.0) {
            cell *= adjust1;
            if (cell < limit1)
                cell = limit1;
        } else if (pulse > 0.0) {
            cell *= adjust2;
            if (cell > limit2)
                cell = limit2;
        }

        pulse *= phase;
    }

    if (dst->index == 0)
        dst->index = dst->cnt;

    return (dst->index == 0) ? 1 : 0;
}

static uint32_t
pfi_bit_diff(const uint8_t *p1, uint32_t i1, const uint8_t *p2, uint32_t i2, uint32_t cnt)
{
    uint32_t ret = 0;
    for (uint32_t i = 0; i < cnt; i++) {
        if (pce_bit_get(p1, i1 + i) != pce_bit_get(p2, i2 + i))
            ret++;
    }
    return ret;
}

static void
pfi_dec_fold_mindiff(pfi_dec_buf_t *bit, uint32_t window, uint32_t max_cmp)
{
    if (bit->index < 256u || bit->cnt <= bit->index || (bit->cnt - bit->index) < 256u)
        return;

    uint32_t min_val = 0xffffffffu;
    uint32_t min_pos = bit->index;

    for (uint32_t i = 1u; i < window; i++) {
        const uint32_t pos = (i & 1u) ? (bit->index - i / 2u) : (bit->index + i / 2u);
        if (pos >= bit->cnt)
            continue;
        uint32_t cnt = bit->cnt - pos;
        if (cnt > pos)
            cnt = pos;
        if (cnt > max_cmp)
            cnt = max_cmp;
        if (cnt < 64u)
            continue;

        const uint32_t val = pfi_bit_diff(bit->buf, 0, bit->buf, pos, cnt);
        if (val < min_val) {
            min_val = val;
            min_pos = pos;
        }
        if (val == 0)
            break;
    }

    bit->index = min_pos;
}

static void
pfi_decode_clock_events(pfi_dec_buf_t *bit, uint32_t nominal_rate, pce_bclk_evt_t **out_evts, uint32_t *out_cnt)
{
    *out_evts = NULL;
    *out_cnt  = 0;

    if (bit->index == 0 || nominal_rate == 0)
        return;

    pfi_dec_clock_median(bit);
    pfi_dec_clock_average(bit);

    const uint32_t tolerance = 10u; /* 1% */
    uint32_t       clk       = nominal_rate;
    uint32_t       clk_min   = ((1000u - tolerance) * clk + 500u) / 1000u;
    uint32_t       clk_max   = ((1000u + tolerance) * clk + 500u) / 1000u;
    uint32_t       cnt_min   = 0;
    uint32_t       cnt_max   = 0;
    int            have_clk  = 0;

    pce_bclk_evt_t *evts = NULL;
    uint32_t        cnt  = 0;

    for (uint32_t i = 0; i < bit->index; i++) {
        if (bit->clk[i] < clk_min) {
            cnt_min++;
            cnt_max = 0;
        } else if (bit->clk[i] > clk_max) {
            cnt_max++;
            cnt_min = 0;
        } else {
            cnt_min = 0;
            cnt_max = 0;
        }

        if (cnt_min > 255u || cnt_max > 255u) {
            const uint32_t n = (cnt_min > cnt_max) ? cnt_min : cnt_max;
            uint64_t       v = 0;
            for (uint32_t j = 0; j < n; j++)
                v += bit->clk[i - j];

            clk          = (uint32_t) (v / n);
            uint32_t val = (uint32_t) ((65536ULL * clk) / nominal_rate);
            if (val > 64880u && val < 66192u) {
                clk = nominal_rate;
                val = 0;
            }

            pce_bclk_evt_t *tmp = (pce_bclk_evt_t *) realloc(evts, (cnt + 1u) * sizeof(pce_bclk_evt_t));
            if (tmp != NULL) {
                evts           = tmp;
                evts[cnt].pos  = i - n + 1u;
                evts[cnt].val  = val;
                cnt++;
            }

            clk_min  = ((1000u - tolerance) * clk + 500u) / 1000u;
            clk_max  = ((1000u + tolerance) * clk + 500u) / 1000u;
            cnt_min  = 0;
            cnt_max  = 0;
            have_clk = (val != 0);
        }
    }

    if (have_clk && cnt > 0 && evts[0].pos > 0) {
        pce_bclk_evt_t *tmp = (pce_bclk_evt_t *) realloc(evts, (cnt + 1u) * sizeof(pce_bclk_evt_t));
        if (tmp != NULL) {
            evts = tmp;
            memmove(evts + 1, evts, cnt * sizeof(pce_bclk_evt_t));
            evts[0].pos = 0;
            evts[0].val = 0;
            cnt++;
        }
    }

    *out_evts = evts;
    *out_cnt  = cnt;
}

static uint32_t
pfi_count_marks(const uint8_t *buf, uint32_t size_bits)
{
    uint16_t w1 = 0, w2 = 0, w3 = 0;
    uint32_t marks = 0;

    for (uint32_t i = 0; i < size_bits; i++) {
        const uint16_t bit = (uint16_t) pce_bit_get(buf, i);
        w1                 = (uint16_t) ((w1 << 1) | (w2 >> 15));
        w2                 = (uint16_t) ((w2 << 1) | (w3 >> 15));
        w3                 = (uint16_t) ((w3 << 1) | bit);

        if (i >= 47u && w1 == 0x4489u && w2 == 0x4489u && w3 == 0x4489u)
            marks++;
        if (i >= 15u && (w3 == 0xf57eu || w3 == 0xf56fu || w3 == 0xf56au))
            marks++;
    }
    return marks;
}

/* Read a byte from the data cells that follow cell pos (clock cell first). */
static int
pfi_cells_byte(const uint8_t *buf, uint32_t size_bits, uint32_t pos, uint8_t *val)
{
    uint8_t v = 0;

    if ((pos + 16u) >= size_bits)
        return 1;
    for (uint32_t i = 0; i < 8u; i++)
        v = (uint8_t) ((v << 1) | pce_bit_get(buf, pos + 2u + 2u * i));
    *val = v;
    return 0;
}

/* Count the MFM and FM ID fields with a good CRC; first_cyl (if not NULL)
   gets the cylinder of the first one, or -1. */
static uint32_t
pfi_scan_ids(const uint8_t *buf, uint32_t size_bits, int *first_cyl)
{
    uint64_t sh  = 0;
    uint32_t cnt = 0;

    if (first_cyl != NULL)
        *first_cyl = -1;
    if (buf == NULL)
        return 0;

    for (uint32_t i = 0; i < size_bits; i++) {
        sh = (sh << 1) | (uint64_t) pce_bit_get(buf, i);

        uint8_t  hdr[8];
        uint32_t n;
        if (sh == 0x4489448944895554ULL) {
            /* MFM: A1 A1 A1 (missing clock) FE */
            hdr[0] = hdr[1] = hdr[2] = 0xa1;
            hdr[3] = 0xfe;
            n      = 4;
        } else if ((i >= 31u) && ((sh & 0xffffffffULL) == 0xaaaaf57eULL)) {
            /* FM: 00 then FE with clock C7 */
            hdr[0] = 0xfe;
            n      = 1;
        } else
            continue;

        uint8_t  id[6];
        uint32_t pos = i;
        int      bad = 0;
        for (int k = 0; (k < 6) && !bad; k++, pos += 16u)
            bad = pfi_cells_byte(buf, size_bits, pos, &id[k]);
        if (bad)
            continue;

        memcpy(hdr + n, id, 4);
        const uint16_t crc = pce_crc16_ccitt(0xffffu, hdr, n + 4u);
        if (crc == (uint16_t) ((id[4] << 8) | id[5])) {
            if ((cnt == 0) && (first_cyl != NULL))
                *first_cyl = id[0];
            cnt++;
        }
    }

    return cnt;
}

/* How well the first revolution decodes at rate: good ID fields first,
   address marks to break ties. 0 if it doesn't decode. */
static uint64_t
pfi_rate_score(const pfi_raw_trk_t *trk, uint32_t rate, pfi_dec_buf_t *buf)
{
    if (pfi_trk_decode_bits(trk, buf, rate, 1u) != 0)
        return 0;

    return ((uint64_t) pfi_scan_ids(buf->buf, buf->index, NULL) << 32) |
           pfi_count_marks(buf->buf, buf->index);
}

static uint32_t
pfi_detect_track_rate(const pfi_raw_trk_t *trk, pfi_dec_buf_t *out_rev0, int *have_rev0, uint32_t disk_rate)
{
    static const uint32_t candidates[] = { 500000u, 250000u, 1000000u, 300000u, 600000u, 2000000u, 4000000u };

    *have_rev0 = 0;
    if (trk->pulse_cnt < 64u)
        return 500000u;

    /* First guess from the shortest common pulse (2 cells in MFM). */
    uint32_t hist[80] = { 0 };
    for (uint32_t i = 0; i < trk->pulse_cnt; i++) {
        const double us = (1000000.0 * (double) trk->pulse[i]) / (double) trk->clock;
        if (us >= 0.5 && us < 20.0) {
            const int bin = (int) (us * 4.0);
            if (bin >= 0 && bin < 80)
                hist[bin]++;
        }
    }

    int      peak_bin = 16; /* Default 4.0 us -> 500 kHz */
    uint32_t total    = 0;
    for (int b = 2; b < 40; b++)
        total += hist[b];
    if (total > 0) {
        const uint32_t thresh = total / 40u;
        for (int b = 2; b < 32; b++) {
            if (hist[b] > thresh) {
                /* Local peak */
                uint32_t best = hist[b];
                peak_bin      = b;
                for (int k = b + 1; k <= b + 2 && k < 32; k++) {
                    if (hist[k] > best) {
                        best     = hist[k];
                        peak_bin = k;
                    }
                }
                break;
            }
        }
    }

    const double peak_us = ((double) peak_bin + 0.5) / 4.0;
    uint32_t     guess   = 500000u;
    if (peak_us < 0.8)
        guess = 4000000u;
    else if (peak_us < 1.5)
        guess = 2000000u;
    else if (peak_us < 2.7)
        guess = 1000000u;
    else if (peak_us < 3.65)
        guess = 600000u;

    pfi_dec_buf_t best_buf;
    pfi_dec_buf_init(&best_buf);
    uint32_t best_rate  = guess;
    uint64_t best_score = pfi_rate_score(trk, guess, &best_buf);

    /* Good ID fields at the guessed rate settle it. Otherwise (jitter or
       write precompensation can smear the histogram, and FM at 250 kbps
       looks like MFM at 500 kbps) try the others. */
    if ((best_score >> 32) == 0) {
        pfi_dec_buf_t test;
        pfi_dec_buf_init(&test);
        for (size_t i = 0; i < (sizeof(candidates) / sizeof(candidates[0])); i++) {
            if (candidates[i] == guess)
                continue;
            const uint64_t score = pfi_rate_score(trk, candidates[i], &test);
            if (score > best_score) {
                const pfi_dec_buf_t tmp = best_buf;

                best_score = score;
                best_rate  = candidates[i];
                best_buf   = test;
                test       = tmp;
            }
        }
        pfi_dec_buf_free(&test);
    }

    /* No good ID field at any rate (unformatted, or noise past the last
       track): read it at the rate the disk's real tracks use, as a
       controller would. */
    if ((disk_rate != 0) && ((best_score >> 32) == 0) && (best_rate != disk_rate)) {
        pfi_dec_buf_free(&best_buf);
        return disk_rate;
    }

    if (best_score == 0) {
        pfi_dec_buf_free(&best_buf);
        return guess;
    }

    *out_rev0  = best_buf;
    *have_rev0 = 1;
    return best_rate;
}

/* cnt (1-32) bits from bit position pos, first bit in the most significant
   place. Reads only the bytes those bits are in. */
static uint32_t
pfi_bits_get(const uint8_t *buf, uint32_t pos, uint32_t cnt)
{
    const uint32_t first = pos >> 3;
    const uint32_t last  = (pos + cnt - 1u) >> 3;
    uint64_t       v     = 0;

    for (uint32_t i = first; i <= last; i++)
        v = (v << 8) | buf[i];

    v >>= (7u - ((pos + cnt - 1u) & 7u));
    return (uint32_t) (v & ((cnt < 32u) ? ((1ULL << cnt) - 1u) : 0xffffffffULL));
}

#define PFI_MERGE_SKIP  256u
#define PFI_MERGE_DELTA 8

/* Do the two revolutions agree for lock_w bits from i0 + skip + delta (rev0)
   and i1 + skip - delta (rev1), delta split between them as needed? */
static int
pfi_merge_locks(const pfi_dec_rev_t *rev0, uint32_t i0, const pfi_dec_rev_t *rev1, uint32_t i1,
                uint32_t skip, int d, uint32_t lock_w)
{
    const uint32_t a0 = i0 + skip + ((d > 0) ? (uint32_t) d : 0u);
    const uint32_t a1 = i1 + skip + ((d < 0) ? (uint32_t) -d : 0u);

    if (((a0 + lock_w) > rev0->size_bits) || ((a1 + lock_w) > rev1->size_bits))
        return 0;
    return pfi_bits_get(rev0->data, a0, lock_w) == pfi_bits_get(rev1->data, a1, lock_w);
}

static void
pfi_merge_multi_rev_weak(pfi_dec_rev_t *rev0, const pfi_dec_rev_t *rev1)
{
    if (rev0->data == NULL || rev0->weak == NULL || rev1->data == NULL)
        return;

    const uint32_t n0 = rev0->size_bits;
    const uint32_t n1 = rev1->size_bits;
    if (n0 < 64u || n1 < 64u)
        return;

    uint32_t i1       = 0;
    int      failed   = 0; /* A search found nothing up to rev0 bit fail_end */
    uint32_t fail_end = 0;
    int64_t  fail_off = 0; /* i1 - i0 at that search */

    for (uint32_t i0 = 0; i0 < n0 && i1 < n1;) {
        if (pce_bit_get(rev0->data, i0) == pce_bit_get(rev1->data, i1)) {
            i0++;
            i1++;
            continue;
        }

        /* Mismatch: either the bits here really differ between revolutions
           (weak bits: the two re-lock in step once past them), or one
           revolution decoded a bit more or less (a slip, common at write
           splices: they re-lock right away, a few bits apart). Take the
           earliest re-lock; the delta 0 case first at each distance. A failed
           search at the same offset already ruled out distances up to its
           end, so only those past it are new (noise would otherwise cost a
           full search every other bit). */
        const uint32_t rem0   = n0 - i0;
        const uint32_t rem1   = n1 - i1;
        const uint32_t lock_w = (rem0 < 32u || rem1 < 32u) ? 8u : 32u;
        int            found  = 0;
        uint32_t       skip   = 1u;
        if (failed && (((int64_t) i1 - (int64_t) i0) == fail_off) && (i0 < fail_end))
            skip = fail_end - i0 + 1u;
        int            delta  = 0;

        for (; (skip <= PFI_MERGE_SKIP) && !found; skip++) {
            for (int k = 0; (k <= 2 * PFI_MERGE_DELTA) && !found; k++) {
                const int d = (k & 1) ? ((k + 1) / 2) : -(k / 2);
                if (pfi_merge_locks(rev0, i0, rev1, i1, skip, d, lock_w)) {
                    found = 1;
                    delta = d;
                }
            }
            if (found)
                break;
        }

        if (!found) {
            failed   = 1;
            fail_end = i0 + PFI_MERGE_SKIP;
            fail_off = (int64_t) i1 - (int64_t) i0;
            i0++;
            i1++;
            continue;
        }
        failed = 0;

        if (delta == 0) {
            for (uint32_t k = 0; k < skip; k++) {
                if (pce_bit_get(rev0->data, i0 + k) != pce_bit_get(rev1->data, i1 + k)) {
                    pce_bit_set(rev0->weak, i0 + k, 1);
                    pce_bit_set(rev0->data, i0 + k, 1);
                }
            }
        }

        /* After a slip, keep this revolution's bits as decoded. */
        i0 += skip + ((delta > 0) ? (uint32_t) delta : 0u) + lock_w;
        i1 += skip + ((delta < 0) ? (uint32_t) -delta : 0u) + lock_w;
    }
}

#define PFI_HOLE_RUN    8u  /* Cells without flux that no MFM or FM data has */
#define PFI_HOLE_MERGE  64u /* Long runs this close together are one area */
#define PFI_HOLE_MIN    32u /* Shortest damaged area */
#define PFI_HOLE_MAX    8192u

/* Where the formatted part of a track lies: from its first ID field to the
   end of the data field after its last one. 0 if it has no ID field. */
static int
pfi_formatted_span(const uint8_t *buf, uint32_t size_bits, uint32_t *first, uint32_t *last)
{
    uint64_t sh    = 0;
    int      found = 0;

    for (uint32_t i = 0; i < size_bits; i++) {
        sh = (sh << 1) | (uint64_t) pce_bit_get(buf, i);
        const int mfm = (sh == 0x4489448944895554ULL);
        const int fm  = (i >= 31u) && ((sh & 0xffffffffULL) == 0xaaaaf57eULL);
        if (!mfm && !fm)
            continue;

        uint8_t n = 0;
        if (pfi_cells_byte(buf, size_bits, i + 48u, &n))
            continue;
        if (!found)
            *first = (i > 64u) ? (i - 64u) : 0u;
        /* ID, gap, sync and mark, then the data and its CRC. */
        const uint32_t end = i + 16u * (6u + 22u + 16u + (128u << (n & 7u)) + 2u);
        *last              = (end < size_bits) ? end : size_bits;
        found              = 1;
    }

    return found;
}

/* A spot with no magnetic surface (a laser hole, a scratch) gives no flux:
   long runs of cells with no transition, with stray pulses between them.
   Store it as 86F holes (surface bit set, data bit clear): they read as
   noise and, unlike weak bits, a write doesn't take there, as on the real
   disk. Only inside the formatted part of a track, so erased or
   unformatted media stays writable. raw is the revolution as decoded,
   before weak bits were merged into it. */
static int
pfi_mark_holes(pfi_dec_rev_t *rev, const uint8_t *raw)
{
    uint32_t first, last;
    int      marked = 0;

    if ((rev->data == NULL) || (rev->weak == NULL) || (raw == NULL) ||
        !pfi_formatted_span(raw, rev->size_bits, &first, &last))
        return 0;

    uint32_t area_start = 0, area_end = 0, runs = 0;
    uint32_t zeros = 0;

    for (uint32_t i = first; i <= last; i++) {
        const int bit = (i < last) ? pce_bit_get(raw, i) : 1;
        if (!bit) {
            zeros++;
            continue;
        }

        if (zeros >= PFI_HOLE_RUN) {
            const uint32_t run_start = i - zeros;
            if (runs && ((run_start - area_end) <= PFI_HOLE_MERGE)) {
                area_end = i;
                runs++;
            } else {
                if ((runs >= 2u) && ((area_end - area_start) >= PFI_HOLE_MIN) &&
                    ((area_end - area_start) <= PFI_HOLE_MAX)) {
                    for (uint32_t k = area_start; k < area_end; k++) {
                        pce_bit_set(rev->weak, k, 1);
                        pce_bit_set(rev->data, k, 0);
                    }
                    marked = 1;
                }
                area_start = run_start;
                area_end   = i;
                runs       = 1;
            }
        }
        zeros = 0;
    }

    if ((runs >= 2u) && ((area_end - area_start) >= PFI_HOLE_MIN) && ((area_end - area_start) <= PFI_HOLE_MAX)) {
        for (uint32_t k = area_start; k < area_end; k++) {
            pce_bit_set(rev->weak, k, 1);
            pce_bit_set(rev->data, k, 0);
        }
        marked = 1;
    }

    return marked;
}

static int
pfi_decode_track(pfi_img_t *img, int c, int h)
{
    pfi_raw_trk_t *raw = &img->raw[c][h];
    pfi_dec_trk_t *dec = &img->dec[c][h];

    if (dec->decoded)
        return 1;
    if (!raw->present || raw->failed)
        return 0;

    const int lazy = (img->src.fetch != NULL);
    if (lazy && (raw->pulse_cnt == 0)) {
        const int step = (img->src_step > 0) ? img->src_step : 1;
        if (img->src.fetch(img->src.priv, c * step, h, raw) || (raw->clock == 0) || (raw->pulse_cnt == 0)) {
            pfi_raw_drop(raw);
            raw->failed = 1;
            pfi_log("PFI: No flux for track %d.%d\n", c, h);
            return 0;
        }
    }

    pfi_dec_buf_t bit;
    pfi_dec_buf_init(&bit);
    int            have_rev0 = 0;
    const uint32_t rate      = pfi_detect_track_rate(raw, &bit, &have_rev0, img->max_clock);
    dec->bit_rate            = rate;

    const uint32_t available_revs = (raw->index_cnt >= 2u) ? (raw->index_cnt - 1u) : 1u;
    const uint32_t to_decode      = (available_revs > PFI_MAX_REVS) ? PFI_MAX_REVS : available_revs;

    for (uint32_t r = 0; r < to_decode; r++) {
        if (!(r == 0 && have_rev0)) {
            if (pfi_trk_decode_bits(raw, &bit, rate, r + 1u) != 0)
                continue;
        }

        pfi_dec_fold_mindiff(&bit, 512u, 4096u);

        uint32_t size_bits = bit.index;
        if (size_bits > PCE_TRACK_MAX_BITS)
            size_bits = PCE_TRACK_MAX_BITS;
        const size_t byte_len = (size_bits + 7u) >> 3;
        if (byte_len == 0)
            continue;

        pfi_dec_rev_t *rev = &dec->revs[dec->rev_cnt];
        rev->data          = (uint8_t *) calloc(1, byte_len);
        rev->weak          = (uint8_t *) calloc(1, byte_len);
        if (rev->data == NULL || rev->weak == NULL) {
            free(rev->data);
            free(rev->weak);
            continue;
        }

        /* Weak bits come from revolutions that disagree (merged below).
           A single pulse halfway between cells is ordinary jitter on a
           real capture; PCE only flags those on request too. */
        memcpy(rev->data, bit.buf, byte_len);
        rev->size_bits = size_bits;
#ifdef PHYSICAL_STORAGE
        const size_t phase_bytes = (size_bits + 1u) >> 1;
        rev->phase = (uint8_t *) malloc(phase_bytes);
        if (rev->phase)
            memcpy(rev->phase, bit.phase, phase_bytes);
#endif

        pfi_decode_clock_events(&bit, rate, &rev->bclk, &rev->bclk_cnt);
        dec->rev_cnt++;
    }

    pfi_dec_buf_free(&bit);

    /* A lazy source can supply the pulses again; don't keep them around. */
    if (lazy)
        pfi_raw_drop(raw);

    if (dec->rev_cnt == 0) {
        raw->failed = 1;
        return 0;
    }

    /* The first revolution as decoded, for finding holes once weak bits
       have been merged into it. */
    const size_t rev0_len = (dec->revs[0].size_bits + 7u) >> 3;
    uint8_t     *rev0_raw = (uint8_t *) malloc(rev0_len ? rev0_len : 1u);
    if (rev0_raw != NULL)
        memcpy(rev0_raw, dec->revs[0].data, rev0_len);

    for (uint32_t r = 1u; r < dec->rev_cnt; r++)
        pfi_merge_multi_rev_weak(&dec->revs[0], &dec->revs[r]);

    pfi_mark_holes(&dec->revs[0], rev0_raw);
    free(rev0_raw);

    for (size_t i = 0; i < rev0_len; i++) {
        if (dec->revs[0].weak[i] != 0) {
            dec->has_weak = 1;
            img->has_weak = 1;
            break;
        }
    }

    const int is_mfm = pce_detect_track_mfm(dec->revs[0].data, dec->revs[0].size_bits, rate);
    dec->side_flags  = pce_side_flags_from_clock(rate, dec->revs[0].size_bits, is_mfm);
    dec->decoded     = 1;

    /* Only tracks with real sectors decide the disk's density. */
    if ((pfi_scan_ids(dec->revs[0].data, dec->revs[0].size_bits, NULL) > 0) && (rate > img->max_clock))
        img->max_clock = rate;
    if (rate > img->any_clock)
        img->any_clock = rate;

    return 1;
}

/* Cylinder number in the first ID field with a good CRC, or -1. */
static int
pfi_rev_first_id_cyl(const pfi_dec_rev_t *rev)
{
    int cyl;

    pfi_scan_ids(rev->data, rev->size_bits, &cyl);
    return cyl;
}

/* A 40-track disk captured in an 80-track drive has its tracks at the even
   head positions, with the odd ones between tracks. */
static int
pfi_img_is_double_stepped(pfi_img_t *img, int only_even)
{
    static const int probe[] = { 2, 4, 6, 8, 10, 16, 20, 30 };
    int              votes   = 0;

    if (only_even)
        return 1;

    for (size_t i = 0; i < (sizeof(probe) / sizeof(probe[0])); i++) {
        const int pc = probe[i];
        if (pc > img->max_cyl)
            break;
        for (int h = 0; h < img->sides; h++) {
            if (!img->raw[pc][h].present || !pfi_decode_track(img, pc, h))
                continue;
            const pfi_dec_trk_t *dec = &img->dec[pc][h];
            const int            id  = pfi_rev_first_id_cyl(&dec->revs[0]);
            if (id < 0)
                continue;
            if (id != (pc / 2))
                return 0;
            votes++;
            break;
        }
    }

    return (votes >= 2);
}

static void
pfi_img_scan(pfi_img_t *img, int *any, int *head1, int *max_cyl, int *only_even)
{
    *any       = 0;
    *head1     = 0;
    *max_cyl   = 0;
    *only_even = 1;

    for (int c = 0; c < PFI_MAX_CYL; c++) {
        for (int h = 0; h < PFI_MAX_HEAD; h++) {
            if (!img->raw[c][h].present)
                continue;
            *any = 1;
            if (h == 1)
                *head1 = 1;
            if (c > *max_cyl)
                *max_cyl = c;
            if (c & 1)
                *only_even = 0;
        }
    }
}

/* Work out the geometry once all the tracks are known. */
static int
pfi_img_finish(pfi_img_t *img)
{
    int any, head1, max_cyl, only_even;

    if (img->src_step < 1)
        img->src_step = 1;

    pfi_img_scan(img, &any, &head1, &max_cyl, &only_even);
    if (!any)
        return 0;

    img->sides   = head1 ? 2 : 1;
    img->max_cyl = max_cyl;

    if ((max_cyl > 43) && pfi_img_is_double_stepped(img, only_even)) {
        /* Keep the even head positions only. Even sources have already
           moved down by the time their slot is reused, odd ones go. */
        for (int c = 1; c < PFI_MAX_CYL; c++) {
            for (int h = 0; h < PFI_MAX_HEAD; h++) {
                pfi_raw_trk_free(&img->raw[c][h]);
                pfi_dec_trk_free(&img->dec[c][h]);
                if ((c * 2) < PFI_MAX_CYL) {
                    img->raw[c][h] = img->raw[c * 2][h];
                    img->dec[c][h] = img->dec[c * 2][h];
                    memset(&img->raw[c * 2][h], 0, sizeof(pfi_raw_trk_t));
                    memset(&img->dec[c * 2][h], 0, sizeof(pfi_dec_trk_t));
                }
            }
        }
        img->src_step *= 2;

        pfi_img_scan(img, &any, &head1, &max_cyl, &only_even);
        img->sides   = head1 ? 2 : 1;
        img->max_cyl = max_cyl;
        pfi_log("PFI: Double-stepped capture, using %d cylinders\n", max_cyl + 1);
    }

    img->track_width = (img->max_cyl > 43) ? 1 : 0;
    return 1;
}

static int
pfi_img_export_86f(pfi_img_t *img, FILE *d86f_fp)
{
    if (img == NULL || d86f_fp == NULL)
        return 0;

    for (int c = 0; c <= img->max_cyl && c < PFI_MAX_CYL; c++) {
        for (int h = 0; h < img->sides && h < PFI_MAX_HEAD; h++) {
            if (img->raw[c][h].present)
                pfi_decode_track(img, c, h);
        }
    }

    /* Check if any decoded track has weak bits */
    uint8_t has_weak = img->has_weak;
    for (int c = 0; c <= img->max_cyl && !has_weak; c++) {
        for (int h = 0; h < img->sides && !has_weak; h++) {
            if (img->dec[c][h].decoded && img->dec[c][h].has_weak)
                has_weak = 1;
        }
    }

    const uint32_t disk_clock = img->max_clock ? img->max_clock : (img->any_clock ? img->any_clock : 500000u);
    const uint8_t  hole       = pce_disk_hole_from_clock(disk_clock);
    const uint16_t disk_flags = (uint16_t) (0x1080u | (has_weak ? 1u : 0u) | ((uint16_t) hole << 1) |
                                            ((img->sides == 2) ? 8u : 0u));
    const uint32_t magic      = 0x46423638u;
    const uint16_t version    = D86FVER;
    const int      tt_entries = (img->sides == 2) ? 512 : 256;
    const size_t   tt_bytes   = (size_t) tt_entries * sizeof(uint32_t);
    uint32_t       tt[512]    = { 0 };

    if (fseek(d86f_fp, 0, SEEK_SET) != 0)
        return 0;

    fwrite(&magic, 4, 1, d86f_fp);
    fwrite(&version, 2, 1, d86f_fp);
    fwrite(&disk_flags, 2, 1, d86f_fp);
    fwrite(tt, 1, tt_bytes, d86f_fp);

    const int shift      = (img->max_cyl <= 43) ? 1 : 0;
    const int out_cyls   = (img->max_cyl < 39) ? 40 : (img->max_cyl + 1);
    const uint16_t def_sf = (hole == 2) ? 0x0bu : ((hole == 1) ? 0x08u : 0x0au);

    for (int c = 0; c < out_cyls && (c << shift) < 256; c++) {
        for (int thin = 0; thin < (1 << shift); thin++) {
            for (int h = 0; h < img->sides; h++) {
                const int logical = (img->sides == 2) ? (((c << shift) + thin) * 2 + h)
                                                      : ((c << shift) + thin);
                if (logical >= tt_entries)
                    continue;

                const pfi_dec_trk_t *dec = &img->dec[c][h];
                const int            has_dec = (dec->decoded && dec->rev_cnt > 0);
                uint16_t             sf      = has_dec ? dec->side_flags : def_sf;
                const uint32_t       bits    = has_dec ? dec->revs[0].size_bits : pce_default_track_bits(sf);
                const uint32_t       arr_sz  = ((bits + 15u) >> 4) << 1;
                const uint32_t       ihp     = 0;

                const long off = ftell(d86f_fp);
                if (off < 0)
                    return 0;
                tt[logical] = (uint32_t) off;

                /* Keep the decoded clock changes, and an exact base rate that
                   isn't a standard one, as a variable bit rate track. */
                const pfi_dec_rev_t *rev0    = has_dec ? &dec->revs[0] : NULL;
                uint32_t             evt_cnt = (rev0 != NULL) ? rev0->bclk_cnt : 0u;
                const int            vbr     = has_dec && ((evt_cnt > 0) ||
                                                           (dec->bit_rate != d86f_rate_code_hz(sf)));
                if (evt_cnt > D86F_MAX_CLOCK_EVENTS)
                    evt_cnt = D86F_MAX_CLOCK_EVENTS;
                if (vbr)
                    sf = (uint16_t) ((sf & ~7u) | D86F_RATE_VARIABLE);

                fwrite(&sf, 2, 1, d86f_fp);
                fwrite(&bits, 4, 1, d86f_fp);
                fwrite(&ihp, 4, 1, d86f_fp);

                uint8_t *tmp = (uint8_t *) calloc(1, arr_sz);
                if (tmp == NULL)
                    return 0;

                if (has_dec && dec->revs[0].data != NULL) {
                    const size_t copy_len = ((bits + 7u) >> 3);
                    memcpy(tmp, dec->revs[0].data, (copy_len < arr_sz) ? copy_len : arr_sz);
                }
                fwrite(tmp, 1, arr_sz, d86f_fp);

                if (has_weak) {
                    memset(tmp, 0, arr_sz);
                    if (has_dec && dec->revs[0].weak != NULL) {
                        const size_t copy_len = ((bits + 7u) >> 3);
                        memcpy(tmp, dec->revs[0].weak, (copy_len < arr_sz) ? copy_len : arr_sz);
                    }
                    fwrite(tmp, 1, arr_sz, d86f_fp);
                }

                if (vbr) {
                    const uint32_t clk_hdr[2] = { dec->bit_rate, evt_cnt };
                    fwrite(clk_hdr, 4, 2, d86f_fp);
                    if (evt_cnt > 0)
                        fwrite(rev0->bclk, sizeof(d86f_clock_evt_t), evt_cnt, d86f_fp);
                }

                free(tmp);
            }
        }
    }

    /* d86f_load() rejects files smaller than 51052 bytes. */
    const long cur_len = ftell(d86f_fp);
    if (cur_len >= 0 && cur_len < 51052L) {
        const size_t pad = (size_t) (51052L - cur_len);
        uint8_t     *z   = (uint8_t *) calloc(1, pad);
        if (z != NULL) {
            fwrite(z, 1, pad, d86f_fp);
            free(z);
        }
    }

    fseek(d86f_fp, 8, SEEK_SET);
    fwrite(tt, 1, tt_bytes, d86f_fp);
    fflush(d86f_fp);
    return 1;
}

int
pfi_convert_fp_to_86f(FILE *pfi_fp, FILE *d86f_fp)
{
    if (pfi_fp == NULL || d86f_fp == NULL)
        return 0;

    pfi_img_t *img = (pfi_img_t *) calloc(1, sizeof(pfi_img_t));
    if (img == NULL)
        return 0;

    if (!pfi_parse_stream(pfi_fp, img)) {
        pfi_img_free(img);
        free(img);
        return 0;
    }

    const int ret = pfi_img_export_86f(img, d86f_fp);
    pfi_img_free(img);
    free(img);
    return ret;
}

int
pfi_convert_to_86f(const char *pfi_path, const char *d86f_path)
{
    if (pfi_path == NULL || d86f_path == NULL)
        return 0;

    FILE *in = plat_fopen((char *) pfi_path, "rb");
    if (in == NULL)
        return 0;

    FILE *out = plat_fopen((char *) d86f_path, "wb");
    if (out == NULL) {
        fclose(in);
        return 0;
    }

    const int ret = pfi_convert_fp_to_86f(in, out);
    fclose(out);
    fclose(in);
    return ret;
}

static uint16_t
pfi_disk_flags(void *priv)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const pfi_t       *dev = (const pfi_t *) drv->local;
    return dev ? dev->img.disk_flags : 0;
}

static uint16_t
pfi_side_flags(void *priv)
{
    const fdd_drive_t *drv  = (const fdd_drive_t *) priv;
    const pfi_t       *dev  = (const pfi_t *) drv->local;
    const int          side = fdd_get_head((void *) drv) & 1;

    if (dev == NULL)
        return 0x0a;
    return dev->current_side_flags[side];
}

static uint32_t
pfi_get_raw_size(void *priv, int side)
{
    const fdd_drive_t *drv = (const fdd_drive_t *) priv;
    const pfi_t       *dev = (const pfi_t *) drv->local;

    if (dev == NULL)
        return 100000u;

    side &= 1;
    return dev->current_size_bits[side] ? dev->current_size_bits[side] : 100000u;
}

static int32_t
pfi_extra_bit_cells(void *priv, int side)
{
    return (int32_t) pfi_get_raw_size(priv, side);
}

static uint16_t *
pfi_encoded_data(void *priv, int side)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev = (pfi_t *) drv->local;

    return (uint16_t *) dev->track_data[side & 1];
}

static uint16_t *
pfi_surface_data(void *priv, int side)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev = (pfi_t *) drv->local;

    if (!dev->img.has_weak)
        return NULL;

    return (uint16_t *) dev->track_surface[side & 1];
}

static uint64_t
pfi_byteperiod(void *priv)
{
    fdd_drive_t *drv         = (fdd_drive_t *) priv;
    const pfi_t *dev         = (const pfi_t *) drv->local;
    uint64_t     base_period = d86f_byteperiod(priv);

    if (dev == NULL || fdd_get_turbo(drv) || dev->cur_track < 0 || dev->cur_track >= PFI_MAX_CYL)
        return base_period;

    const int            side = fdd_get_head(drv) & 1;
    const pfi_dec_trk_t *dec  = &dev->img.dec[dev->cur_track][side];
    if (!dec->decoded || dec->rev_cnt == 0)
        return base_period;

    const pfi_dec_rev_t *rev = &dec->revs[dec->cur_rev % dec->rev_cnt];
    if (rev->bclk_cnt == 0)
        return base_period;

    return d86f_clock_scale_period(base_period, rev->bclk, rev->bclk_cnt, d86f_get_track_pos(drv));
}

static void
pfi_load_side(fdd_drive_t *drv, int side)
{
    pfi_t *dev = (pfi_t *) drv->local;
#ifdef PHYSICAL_STORAGE
    d86f_flux_phase(drv, side, NULL, 0);
#endif
    memset(dev->track_data[side], 0, sizeof(dev->track_data[side]));
    memset(dev->track_surface[side], 0, sizeof(dev->track_surface[side]));

    if (dev->cur_track >= 0 && dev->cur_track < PFI_MAX_CYL && dev->img.raw[dev->cur_track][side].present) {
        if (pfi_decode_track(&dev->img, dev->cur_track, side)) {
            pfi_dec_trk_t       *dec = &dev->img.dec[dev->cur_track][side];
            const pfi_dec_rev_t *rev = &dec->revs[dec->cur_rev % dec->rev_cnt];
            const size_t         len = (rev->size_bits + 7u) >> 3;

            if (rev->data != NULL && len > 0)
                memcpy(dev->track_data[side], rev->data, len);
            if (rev->weak != NULL && len > 0)
                memcpy(dev->track_surface[side], rev->weak, len);
#ifdef PHYSICAL_STORAGE
            d86f_flux_phase(drv, side, rev->phase, rev->size_bits);
#endif

            dev->current_side_flags[side] = dec->side_flags;
            dev->current_size_bits[side]  = rev->size_bits ? rev->size_bits : pce_default_track_bits(dec->side_flags);
            if (dec->has_weak) {
                dev->img.has_weak = 1;
                dev->img.disk_flags |= 1u;
            }
            return;
        }
    }

    const uint8_t hole = (uint8_t) ((dev->img.disk_flags >> 1) & 3u);
    uint16_t      sf   = 0x0au;
    if (hole == 1)
        sf = 0x08u;
    else if (hole == 2)
        sf = 0x0bu;
    dev->current_side_flags[side] = sf;
    dev->current_size_bits[side]  = pce_default_track_bits(sf);
}

static void
pfi_read_revolution(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev = (pfi_t *) drv->local;

    if (dev == NULL || dev->cur_track < 0 || dev->cur_track >= PFI_MAX_CYL)
        return;

    for (int side = 0; side < dev->img.sides; side++) {
        pfi_dec_trk_t *dec = &dev->img.dec[dev->cur_track][side];
        if (dec->decoded && dec->rev_cnt > 1u) {
            dec->cur_rev = (dec->cur_rev + 1u) % dec->rev_cnt;
            pfi_load_side(drv, side);
        }
    }
}

static void
pfi_seek(void *priv, int track)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev = (pfi_t *) drv->local;

    if (dev == NULL)
        return;

    if (!dev->img.track_width && fdd_doublestep_40(drv))
        track /= 2;
    if (track < 0)
        track = 0;

    dev->cur_track = track;
    d86f_set_cur_track(drv, track);

    pfi_load_side(drv, 0);
    pfi_load_side(drv, 1);
}

static int
pfi_export_86f_hook(void *priv, const char *fn)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev = (pfi_t *) drv->local;

    if (dev == NULL || fn == NULL)
        return 0;

    FILE *out = plat_fopen((char *) fn, "wb");
    if (out == NULL)
        return 0;

    const int ret = pfi_img_export_86f(&dev->img, out);
    fclose(out);
    return ret;
}

/* Hand a parsed image to the drive. */
static void
pfi_attach(fdd_drive_t *drv, pfi_t *dev, const char *fn)
{
    /* Decode track 0 to establish nominal hole/density and weak flag. */
    for (int h = 0; h < dev->img.sides; h++) {
        if (dev->img.raw[0][h].present)
            pfi_decode_track(&dev->img, 0, h);
    }

    const uint8_t hole   = pce_disk_hole_from_clock(dev->img.max_clock ? dev->img.max_clock :
                                                    (dev->img.any_clock ? dev->img.any_clock : 500000u));
    dev->img.disk_flags  = (uint16_t) (0x1080u | (dev->img.has_weak ? 1u : 0u) | ((uint16_t) hole << 1) |
                                       ((dev->img.sides == 2) ? 8u : 0u) | 0x10u);

    drv->local = dev;

    drv->d86f_handler.disk_flags        = pfi_disk_flags;
    drv->d86f_handler.side_flags        = pfi_side_flags;
    drv->d86f_handler.writeback         = null_writeback;
    drv->d86f_handler.set_sector        = null_set_sector;
    drv->d86f_handler.format_track      = null_format_track;
    drv->d86f_handler.read_data         = NULL;
    drv->d86f_handler.write_data        = null_write_data;
    drv->d86f_handler.format_conditions = null_format_conditions;
    drv->d86f_handler.extra_bit_cells   = pfi_extra_bit_cells;
    drv->d86f_handler.encoded_data      = pfi_encoded_data;
    drv->d86f_handler.surface_data      = pfi_surface_data;
    drv->d86f_handler.read_revolution   = pfi_read_revolution;
    drv->d86f_handler.index_hole_pos    = null_index_hole_pos;
    drv->d86f_handler.get_raw_size      = pfi_get_raw_size;
    drv->d86f_handler.export_86f        = pfi_export_86f_hook;
    drv->d86f_handler.check_crc         = 1;
    d86f_set_version(drv, D86FVER);

    d86f_common_handlers(drv);

    const fdd_format_t ops = {
        .seek       = pfi_seek,
        .byteperiod = pfi_byteperiod
    };
    fdd_format_set(drv, &ops);

    pfi_seek(drv, 0);
    pfi_log("PFI: Loaded %s (%d cyls, %d sides)\n", fn, dev->img.max_cyl + 1, dev->img.sides);
    (void) fn;
}

static void
pfi_load_fail(fdd_drive_t *drv, pfi_t *dev)
{
    if (dev != NULL) {
        pfi_img_free(&dev->img);
        if (dev->fp != NULL)
            fclose(dev->fp);
        free(dev);
    }
    drv->local = NULL;
    drv->empty = 1;
    memset(drv->image_path, 0, sizeof(drv->image_path));
}

void
pfi_load(void *priv, char *fn)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev;

    d86f_unregister(drv);
    drv->writeprot = 1;

    dev = (pfi_t *) calloc(1, sizeof(pfi_t));
    if (dev == NULL) {
        pfi_load_fail(drv, NULL);
        return;
    }

    dev->fp = plat_fopen(fn, "rb");
    if ((dev->fp == NULL) || !pfi_parse_stream(dev->fp, &dev->img)) {
        pfi_load_fail(drv, dev);
        return;
    }

    pfi_attach(drv, dev, fn);
}

/* Set up an image from a lazy flux source; the source is closed on failure. */
static int
pfi_flux_img_init(pfi_img_t *img, const pfi_flux_src_t *src)
{
    img->src      = *src;
    img->src_step = 1;

    for (int c = 0; c < PFI_MAX_CYL; c++) {
        for (int h = 0; h < PFI_MAX_HEAD; h++)
            img->raw[c][h].present = src->present[c][h];
    }

    if (!pfi_img_finish(img)) {
        pfi_img_free(img);
        return 0;
    }
    return 1;
}

void
pfi_flux_load(void *priv, char *fn, const pfi_flux_src_t *src)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev;

    d86f_unregister(drv);
    drv->writeprot = 1;

    dev = (pfi_t *) calloc(1, sizeof(pfi_t));
    if (dev == NULL) {
        if (src->close != NULL)
            src->close(src->priv);
        pfi_load_fail(drv, NULL);
        return;
    }

    if (!pfi_flux_img_init(&dev->img, src)) {
        pfi_load_fail(drv, dev);
        return;
    }

    pfi_attach(drv, dev, fn);
}

int
pfi_flux_convert_fp_to_86f(const pfi_flux_src_t *src, FILE *d86f_fp)
{
    pfi_img_t *img = (pfi_img_t *) calloc(1, sizeof(pfi_img_t));

    if (img == NULL) {
        if (src->close != NULL)
            src->close(src->priv);
        return 0;
    }

    if (!pfi_flux_img_init(img, src)) {
        free(img);
        return 0;
    }

    const int ret = (d86f_fp != NULL) ? pfi_img_export_86f(img, d86f_fp) : 0;
    pfi_img_free(img);
    free(img);
    return ret;
}

void
pfi_close(void *priv)
{
    fdd_drive_t *drv = (fdd_drive_t *) priv;
    pfi_t       *dev = (pfi_t *) drv->local;

    if (dev == NULL)
        return;

    d86f_unregister(drv);
    drv->fmt.seek       = NULL;
    drv->fmt.byteperiod = NULL;

    pfi_img_free(&dev->img);
    if (dev->fp != NULL)
        fclose(dev->fp);
    free(dev);
    drv->local = NULL;
}
