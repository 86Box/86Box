/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of KryoFlux raw stream images.
 *
 *          A KryoFlux image is a set of files, one per track, named
 *          <name>NN.H.raw (NN = head position, H = side). Opening any
 *          of them opens the whole set. The flux goes through the PFI
 *          decoder, so these images behave like PFI ones: read-only,
 *          every captured revolution is used.
 *
 * Authors: 86Box Contributors
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/fdd.h>
#include <86box/fdd_img.h>
#include <86box/fdd_pce_common.h>
#include <86box/fdd_pfi.h>
#include <86box/fdd_kryoflux.h>

/* Stream codes */
#define KF_FLUX2_MAX   0x07 /* 00-07: 2-byte flux */
#define KF_NOP1        0x08
#define KF_NOP2        0x09
#define KF_NOP3        0x0a
#define KF_OVL16       0x0b
#define KF_FLUX3       0x0c
#define KF_OOB         0x0d /* 0E-FF: 1-byte flux */

/* Out-of-band block types */
#define KF_OOB_INFO    0x01
#define KF_OOB_INDEX   0x02
#define KF_OOB_END     0x03
#define KF_OOB_KFINFO  0x04
#define KF_OOB_EOF     0x0d

/* Default sample clock: ((18.432 MHz * 73) / 14) / 2 / 2 */
#define KF_DEF_SCK     24027428.5714285
#define KF_MAX_FILE    0x4000000u
#define KF_MAX_CYL     100 /* Two-digit track numbers */
#define KF_SUFFIX_LEN  8   /* "NN.H.raw" */

typedef struct kf_t {
    char  *base; /* Path up to the track number */
    char   ext[8];
    size_t base_len;
} kf_t;

#ifdef ENABLE_KRYOFLUX_LOG
int kryoflux_do_log = ENABLE_KRYOFLUX_LOG;

static void
kryoflux_log(const char *fmt, ...)
{
    va_list ap;

    if (kryoflux_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define kryoflux_log(fmt, ...)
#endif

static uint32_t
kf_get_u32_le(const uint8_t *buf, size_t ofs)
{
    return (uint32_t) buf[ofs] | ((uint32_t) buf[ofs + 1] << 8) |
           ((uint32_t) buf[ofs + 2] << 16) | ((uint32_t) buf[ofs + 3] << 24);
}

/* Parse "sck=<number>" out of a KFInfo string. Done by hand, as strtod()
   follows the locale's decimal separator. */
static int
kf_parse_sck(const uint8_t *buf, uint32_t len, double *sck)
{
    for (uint32_t i = 0; (i + 4u) < len; i++) {
        if (memcmp(buf + i, "sck=", 4) != 0)
            continue;
        if ((i > 0) && (buf[i - 1] != ',') && (buf[i - 1] != ' '))
            continue;

        double   val  = 0.0;
        double   frac = 0.0;
        double   div  = 1.0;
        int      dot  = 0;
        int      any  = 0;
        uint32_t j    = i + 4u;

        for (; j < len; j++) {
            const uint8_t ch = buf[j];
            if ((ch >= '0') && (ch <= '9')) {
                any = 1;
                if (dot) {
                    div *= 10.0;
                    frac += (double) (ch - '0') / div;
                } else
                    val = (val * 10.0) + (double) (ch - '0');
            } else if ((ch == '.') && !dot)
                dot = 1;
            else
                break;
        }

        if (any && ((val + frac) >= 1000000.0) && ((val + frac) < 1000000000.0)) {
            *sck = val + frac;
            return 1;
        }
    }
    return 0;
}

static int
kf_read_file(const char *fn, uint8_t **out, uint32_t *out_len)
{
    FILE *fp = plat_fopen((char *) fn, "rb");

    *out     = NULL;
    *out_len = 0;
    if (fp == NULL)
        return 1;

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 1;
    }
    const long len = ftell(fp);
    if ((len <= 0) || ((unsigned long) len > KF_MAX_FILE) || (fseek(fp, 0, SEEK_SET) != 0)) {
        fclose(fp);
        return 1;
    }

    uint8_t *buf = (uint8_t *) malloc((size_t) len);
    if ((buf == NULL) || (fread(buf, 1, (size_t) len, fp) != (size_t) len)) {
        free(buf);
        fclose(fp);
        return 1;
    }
    fclose(fp);

    *out     = buf;
    *out_len = (uint32_t) len;
    return 0;
}

/* Bytes taken by the code at pos, or 0 if it runs past the end. */
static uint32_t
kf_code_len(const uint8_t *buf, uint32_t len, uint32_t pos)
{
    const uint8_t op = buf[pos];
    uint32_t      n;

    if (op <= KF_FLUX2_MAX)
        n = 2;
    else if (op == KF_NOP1)
        n = 1;
    else if (op == KF_NOP2)
        n = 2;
    else if ((op == KF_NOP3) || (op == KF_FLUX3))
        n = 3;
    else if (op == KF_OVL16)
        n = 1;
    else if (op == KF_OOB) {
        if ((pos + 4u) > len)
            return 0;
        if (buf[pos + 1] == KF_OOB_EOF)
            return 4;
        n = 4u + ((uint32_t) buf[pos + 2] | ((uint32_t) buf[pos + 3] << 8));
    } else
        n = 1;

    return ((pos + n) <= len) ? n : 0;
}

static int
kf_add_index(pfi_raw_trk_t *trk, uint64_t when, uint64_t limit)
{
    if (when > limit)
        when = limit;
    if (when > 0xffffffffu)
        return 1;
    return pfi_raw_add_index(trk, (uint32_t) when);
}

static int
kf_fetch(void *priv, int cyl, int head, pfi_raw_trk_t *trk)
{
    const kf_t *dev = (const kf_t *) priv;
    uint8_t    *buf;
    uint32_t    len;
    uint32_t   *idx_pos = NULL; /* Stream position, sample counter pairs */
    uint32_t    idx_cnt = 0;
    uint32_t    idx_cap = 0;
    double      sck     = KF_DEF_SCK;
    int         ret     = 1;

    if ((cyl < 0) || (cyl >= KF_MAX_CYL) || (head < 0) || (head > 1))
        return 1;

    char *fn = (char *) malloc(dev->base_len + KF_SUFFIX_LEN + 1);
    if (fn == NULL)
        return 1;
    sprintf(fn, "%s%02d.%d%s", dev->base, cyl, head, dev->ext);
    const int rd = kf_read_file(fn, &buf, &len);
    free(fn);
    if (rd)
        return 1;

    /* Pass 1: index positions and the sample clock. */
    for (uint32_t pos = 0; pos < len;) {
        const uint32_t n = kf_code_len(buf, len, pos);
        /* kf_code_len() already checks this; spelled out for the analyzers. */
        if ((n == 0) || (n > (len - pos)))
            break;
        if (buf[pos] == KF_OOB) {
            if ((pos + 4u) > len)
                break;
            const uint8_t  type = buf[pos + 1];
            const uint8_t *data = buf + pos + 4;
            if (type == KF_OOB_EOF)
                break;
            if ((type == KF_OOB_INDEX) && (n >= 16u)) {
                if (idx_cnt >= idx_cap) {
                    const uint32_t cap = idx_cap ? (idx_cap * 2u) : 16u;
                    uint32_t      *tmp = (uint32_t *) realloc(idx_pos, cap * 2u * sizeof(uint32_t));
                    if (tmp == NULL)
                        goto done;
                    idx_pos = tmp;
                    idx_cap = cap;
                }
                idx_pos[idx_cnt * 2u]      = kf_get_u32_le(data, 0);
                idx_pos[idx_cnt * 2u + 1u] = kf_get_u32_le(data, 4);
                idx_cnt++;
            } else if (type == KF_OOB_KFINFO)
                kf_parse_sck(data, n - 4u, &sck);
        }
        pos += n;
    }

    pfi_raw_set_clock(trk, (uint32_t) (sck + 0.5));

    /* Pass 2: flux. An index's stream position is that of the flux it
       falls in, and its sample counter the time since the flux before.
       Some writers put the position one flux later, so the time is kept
       within the flux that follows. */
    uint64_t total  = 0;
    uint32_t val    = 0;
    uint32_t stream = 0;
    uint32_t next   = 0;
    uint64_t pend   = 0;
    int      have_p = 0;

    for (uint32_t pos = 0; pos < len;) {
        const uint32_t n = kf_code_len(buf, len, pos);
        if ((n == 0) || (n > (len - pos)))
            break;

        const uint8_t op = buf[pos];
        if (op == KF_OOB) {
            if (((pos + 1u) < len) && (buf[pos + 1] == KF_OOB_EOF))
                break;
            pos += n;
            continue;
        }

        while ((next < idx_cnt) && (stream >= idx_pos[next * 2u])) {
            if (have_p && kf_add_index(trk, pend, total))
                goto done;
            pend   = total + idx_pos[next * 2u + 1u];
            have_p = 1;
            next++;
        }

        uint32_t flux = 0;
        int      have = 0;
        if (op <= KF_FLUX2_MAX) {
            if ((pos + 1u) >= len)
                break;
            flux = ((uint32_t) op << 8) | buf[pos + 1];
            have = 1;
        } else if (op == KF_FLUX3) {
            if ((pos + 2u) >= len)
                break;
            flux = ((uint32_t) buf[pos + 1] << 8) | buf[pos + 2];
            have = 1;
        } else if (op == KF_OVL16)
            val += 0x10000u;
        else if (op > KF_OOB) {
            flux = op;
            have = 1;
        }

        if (have) {
            flux += val;
            val = 0;
            if (pfi_raw_add_pulse(trk, flux))
                goto done;
            total += flux;
            if (have_p) {
                if (kf_add_index(trk, pend, total))
                    goto done;
                have_p = 0;
            }
        }

        stream += n;
        pos += n;
    }

    /* An index right at the end of the stream. */
    if (have_p && kf_add_index(trk, pend, total))
        goto done;
    while ((next < idx_cnt) && (stream >= idx_pos[next * 2u])) {
        if (kf_add_index(trk, total, total))
            goto done;
        next++;
    }
    ret = 0;

done:
    free(idx_pos);
    free(buf);
    return ret;
}

static void
kf_close_src(void *priv)
{
    kf_t *dev = (kf_t *) priv;

    if (dev == NULL)
        return;
    free(dev->base);
    free(dev);
}

/* Does fn name a track of a KryoFlux set? */
static int
kf_name_ok(const char *fn)
{
    const size_t len = strlen(fn);

    if (len < KF_SUFFIX_LEN)
        return 0;

    const char *s = fn + len - KF_SUFFIX_LEN;
    return isdigit((unsigned char) s[0]) && isdigit((unsigned char) s[1]) && (s[2] == '.') &&
           ((s[3] == '0') || (s[3] == '1')) && (s[4] == '.') && !strcasecmp(s + 5, "raw");
}

/* A stream starts with an out-of-band block (stream or KryoFlux info). */
static int
kf_stream_ok(const char *fn)
{
    uint8_t b[4];
    FILE   *fp = plat_fopen((char *) fn, "rb");

    if (fp == NULL)
        return 0;
    const int ok = (fread(b, 1, sizeof(b), fp) == sizeof(b)) && (b[0] == KF_OOB) &&
                   (b[1] >= KF_OOB_INFO) && (b[1] <= KF_OOB_KFINFO);
    fclose(fp);
    return ok;
}

static kf_t *
kf_open(const char *fn, pfi_flux_src_t *src)
{
    if (!kf_name_ok(fn) || !kf_stream_ok(fn))
        return NULL;

    kf_t *dev = (kf_t *) calloc(1, sizeof(kf_t));
    if (dev == NULL)
        return NULL;

    const size_t len = strlen(fn);
    dev->base_len    = len - KF_SUFFIX_LEN;
    dev->base        = (char *) malloc(dev->base_len + 1);
    if (dev->base == NULL) {
        free(dev);
        return NULL;
    }
    memcpy(dev->base, fn, dev->base_len);
    dev->base[dev->base_len] = '\0';
    /* Keep the extension's case for case-sensitive file systems. */
    memcpy(dev->ext, fn + len - 4, 4);
    dev->ext[4] = '\0';

    char *name = (char *) malloc(dev->base_len + KF_SUFFIX_LEN + 1);
    if (name == NULL) {
        kf_close_src(dev);
        return NULL;
    }

    memset(src, 0, sizeof(*src));
    int any = 0;
    for (int c = 0; c < KF_MAX_CYL; c++) {
        for (int h = 0; h < 2; h++) {
            sprintf(name, "%s%02d.%d%s", dev->base, c, h, dev->ext);
            FILE *fp = plat_fopen(name, "rb");
            if (fp == NULL)
                continue;
            if ((fseek(fp, 0, SEEK_END) == 0) && (ftell(fp) > 0)) {
                src->present[c][h] = 1;
                any                = 1;
            }
            fclose(fp);
        }
    }
    free(name);

    if (!any) {
        kf_close_src(dev);
        return NULL;
    }

    src->priv  = dev;
    src->fetch = kf_fetch;
    src->close = kf_close_src;
    kryoflux_log("KryoFlux: Stream set %s*\n", dev->base);
    return dev;
}

void
kryoflux_load(void *priv, char *fn)
{
    fdd_drive_t   *drv = (fdd_drive_t *) priv;
    pfi_flux_src_t src;

    if (kf_open(fn, &src) == NULL) {
        /* Not a KryoFlux stream: .raw is also used for plain sector images. */
        kryoflux_log("KryoFlux: %s is not a stream, trying it as a sector image\n", fn);
        drv->image_close = img_close;
        img_load(drv, fn);
        return;
    }

    pfi_flux_load(drv, fn, &src);
}

void
kryoflux_close(void *priv)
{
    pfi_close(priv);
}

int
kryoflux_convert_to_86f(const char *kf_path, const char *d86f_path)
{
    pfi_flux_src_t src;

    if ((kf_path == NULL) || (d86f_path == NULL) || (kf_open(kf_path, &src) == NULL))
        return 0;

    FILE *out = plat_fopen((char *) d86f_path, "wb");
    if (out == NULL) {
        src.close(src.priv);
        return 0;
    }

    const int ret = pfi_flux_convert_fp_to_86f(&src, out);
    fclose(out);
    return ret;
}
