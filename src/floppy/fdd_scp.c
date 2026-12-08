/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the SuperCard Pro (SCP) flux image format.
 *
 *          The flux goes through the PFI decoder, so SCP images behave
 *          like PFI ones: read-only, every stored revolution is used.
 *
 * Authors: 86Box Contributors
 */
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
#include <86box/fdd_pce_common.h>
#include <86box/fdd_pfi.h>
#include <86box/fdd_scp.h>

#define SCP_HDR_SIZE       16u
#define SCP_TLUT_FLOPPY    168u /* Track entries in a floppy image */
#define SCP_TLUT_MAX       (PFI_MAX_CYL * PFI_MAX_HEAD)
#define SCP_BASE_CLOCK     40000000u /* 25 ns */

#define SCP_FLAG_INDEX     0x01u /* Capture started at the index */
#define SCP_FLAG_EXTENDED  0x40u /* Track table at 0x80 instead of 0x10 */

typedef struct scp_t {
    FILE    *fp;
    uint32_t clock;
    uint8_t  revs;
    uint8_t  index_cued;
    uint32_t tdh[PFI_MAX_CYL][PFI_MAX_HEAD]; /* Track Data Header offsets */
    uint8_t  tnr[PFI_MAX_CYL][PFI_MAX_HEAD]; /* Track number in each header */
} scp_t;

#ifdef ENABLE_SCP_LOG
int scp_do_log = ENABLE_SCP_LOG;

static void
scp_log(const char *fmt, ...)
{
    va_list ap;

    if (scp_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define scp_log(fmt, ...)
#endif

static uint32_t
scp_get_u32_le(const uint8_t *buf, size_t ofs)
{
    return (uint32_t) buf[ofs] | ((uint32_t) buf[ofs + 1] << 8) |
           ((uint32_t) buf[ofs + 2] << 16) | ((uint32_t) buf[ofs + 3] << 24);
}

static int
scp_read_at(FILE *fp, uint32_t ofs, void *buf, size_t cnt)
{
    if (fseek(fp, (long) ofs, SEEK_SET) != 0)
        return 1;
    return (fread(buf, 1, cnt, fp) != cnt);
}

/* Revolution entries (index time, flux count, data offset) of a track,
   without empty trailing ones. Returns the number left. */
static unsigned
scp_read_revs(scp_t *dev, uint32_t tdh, unsigned tnr, uint8_t *buf)
{
    if (scp_read_at(dev->fp, tdh, buf, 4u + 12u * dev->revs))
        return 0;
    if ((buf[0] != 'T') || (buf[1] != 'R') || (buf[2] != 'K') || (buf[3] != (uint8_t) tnr))
        return 0;

    unsigned n = dev->revs;
    while (n > 0) {
        const uint8_t *e = buf + 4u + 12u * (n - 1u);
        if ((scp_get_u32_le(e, 0) != 0) && (scp_get_u32_le(e, 4) != 0))
            break;
        n--;
    }
    return n;
}

static int
scp_fetch(void *priv, int cyl, int head, pfi_raw_trk_t *trk)
{
    scp_t   *dev = (scp_t *) priv;
    uint8_t  hdr[4u + 12u * 255u];
    uint8_t *buf = NULL;
    int      ret = 1;

    if ((cyl < 0) || (cyl >= PFI_MAX_CYL) || (head < 0) || (head >= PFI_MAX_HEAD) || (dev->tdh[cyl][head] == 0))
        return 1;

    const uint32_t tdh   = dev->tdh[cyl][head];
    const unsigned revs  = scp_read_revs(dev, tdh, dev->tnr[cyl][head], hdr);
    unsigned       first = 0;

    /* Not cued at the index: the first revolution starts anywhere. */
    if (!dev->index_cued && (revs > 1u))
        first = 1;
    if (revs <= first)
        return 1;

    pfi_raw_set_clock(trk, dev->clock);

    uint64_t when = 0;
    uint32_t carry = 0;

    if (pfi_raw_add_index(trk, 0))
        return 1;

    for (unsigned r = first; r < revs; r++) {
        const uint8_t *e     = hdr + 4u + 12u * r;
        const uint32_t ticks = scp_get_u32_le(e, 0);
        const uint32_t cnt   = scp_get_u32_le(e, 4);
        const uint32_t ofs   = scp_get_u32_le(e, 8);

        if ((cnt == 0) || (cnt > (PCE_MAX_PFI_DATA / 2u)) || (ofs > (0xffffffffu - tdh)))
            goto done;

        uint8_t *nb = (uint8_t *) realloc(buf, (size_t) cnt * 2u);
        if (nb == NULL)
            goto done;
        buf = nb;
        if (scp_read_at(dev->fp, tdh + ofs, buf, (size_t) cnt * 2u))
            goto done;

        for (uint32_t i = 0; i < cnt; i++) {
            const uint32_t val = pce_get_u16_be(buf, (size_t) i * 2u);
            if (val == 0) {
                /* No transition for 65536 ticks. */
                carry += 0x10000u;
                continue;
            }
            if (pfi_raw_add_pulse(trk, carry + val))
                goto done;
            carry = 0;
        }

        when += ticks;
        if ((when > 0xffffffffu) || pfi_raw_add_index(trk, (uint32_t) when))
            goto done;
    }
    ret = 0;

done:
    free(buf);
    return ret;
}

static void
scp_close_src(void *priv)
{
    scp_t *dev = (scp_t *) priv;

    if (dev == NULL)
        return;
    if (dev->fp != NULL)
        fclose(dev->fp);
    free(dev);
}

/* Parse the header and track table; NULL if this isn't a usable SCP. */
static scp_t *
scp_open(const char *fn, pfi_flux_src_t *src)
{
    uint8_t  hdr[SCP_HDR_SIZE];
    uint8_t  tbuf[4u + 12u * 255u];
    uint32_t tlut[SCP_TLUT_MAX];
    scp_t   *dev = (scp_t *) calloc(1, sizeof(scp_t));

    if (dev == NULL)
        return NULL;

    dev->fp = plat_fopen((char *) fn, "rb");
    if ((dev->fp == NULL) || (fread(hdr, 1, sizeof(hdr), dev->fp) != sizeof(hdr)) ||
        (memcmp(hdr, "SCP", 3) != 0)) {
        scp_close_src(dev);
        return NULL;
    }

    const uint8_t flags = hdr[8];
    const uint8_t width = hdr[9];
    const uint8_t heads = hdr[10];

    dev->revs       = hdr[5];
    dev->clock      = SCP_BASE_CLOCK / ((uint32_t) hdr[11] + 1u);
    dev->index_cued = (flags & SCP_FLAG_INDEX) || (dev->revs == 1);

    /* Only 16-bit flux cells exist in practice. */
    if ((dev->revs == 0) || ((width != 0) && (width != 16)) || (heads > 2)) {
        scp_log("SCP: Unsupported header (revs %u, width %u, heads %u)\n", hdr[5], width, heads);
        scp_close_src(dev);
        return NULL;
    }

    const uint32_t tlut_ofs = (flags & SCP_FLAG_EXTENDED) ? 0x80u : SCP_HDR_SIZE;
    uint32_t       entries  = (flags & SCP_FLAG_EXTENDED) ? SCP_TLUT_MAX : SCP_TLUT_FLOPPY;

    memset(tlut, 0, sizeof(tlut));
    if (fseek(dev->fp, (long) tlut_ofs, SEEK_SET) != 0) {
        scp_close_src(dev);
        return NULL;
    }
    for (uint32_t i = 0; i < entries; i++) {
        uint8_t b[4];
        if (fread(b, 1, 4, dev->fp) != 4) {
            entries = i;
            break;
        }
        tlut[i] = scp_get_u32_le(b, 0);
    }

    /* Some tools write a short table: it ends where the first track starts. */
    for (uint32_t i = 0; i < entries; i++) {
        if ((tlut[i] != 0) && (tlut[i] >= tlut_ofs) && (tlut[i] < (tlut_ofs + entries * 4u)))
            entries = (tlut[i] - tlut_ofs) / 4u;
    }

    /* Tracks with flux; track number = cylinder * 2 + head. */
    uint8_t  have[SCP_TLUT_MAX] = { 0 };
    unsigned sides_seen         = 0;
    for (uint32_t i = 0; i < entries; i++) {
        if (tlut[i] == 0)
            continue;
        const unsigned n = scp_read_revs(dev, tlut[i], i & 0xffu, tbuf);
        if (n == 0)
            continue;
        /* FluxEngine writes dummy headers for empty tracks. */
        const uint8_t *e0 = tbuf + 4u;
        const uint8_t *en = tbuf + 4u + 12u * (n - 1u);
        if (scp_get_u32_le(e0, 8) == (scp_get_u32_le(en, 8) + 2u * scp_get_u32_le(en, 4)))
            continue;
        have[i] = 1;
        sides_seen |= 1u << (i & 1u);
    }

    /* Old single-sided images used consecutive entries for one side. */
    const int legacy_ss = (heads != 0) && (sides_seen == 3u);
    int       any       = 0;

    memset(src, 0, sizeof(*src));
    for (uint32_t i = 0; i < entries; i++) {
        if (!have[i])
            continue;
        const uint32_t tnr = legacy_ss ? (i * 2u + heads - 1u) : i;
        const uint32_t c   = tnr >> 1;
        const uint32_t h   = tnr & 1u;
        if (c >= PFI_MAX_CYL)
            continue;
        dev->tdh[c][h]     = tlut[i];
        dev->tnr[c][h]     = (uint8_t) i;
        src->present[c][h] = 1;
        any                = 1;
    }

    if (!any) {
        scp_close_src(dev);
        return NULL;
    }

    if (legacy_ss) {
        scp_log("SCP: Legacy single-sided image\n");
    }

    src->priv  = dev;
    src->fetch = scp_fetch;
    src->close = scp_close_src;
    scp_log("SCP: %s: %u revs, %u Hz\n", fn, dev->revs, dev->clock);
    return dev;
}

void
scp_load(void *priv, char *fn)
{
    fdd_drive_t   *drv = (fdd_drive_t *) priv;
    pfi_flux_src_t src;

    if (scp_open(fn, &src) == NULL) {
        drv->local = NULL;
        drv->empty = 1;
        memset(drv->image_path, 0, sizeof(drv->image_path));
        return;
    }

    pfi_flux_load(drv, fn, &src);
}

void
scp_close(void *priv)
{
    pfi_close(priv);
}

int
scp_convert_to_86f(const char *scp_path, const char *d86f_path)
{
    pfi_flux_src_t src;

    if ((scp_path == NULL) || (d86f_path == NULL) || (scp_open(scp_path, &src) == NULL))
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
