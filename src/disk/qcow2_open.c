/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 disk image backend: opening, closing and creating
 *          images; backing files (QCOW2, raw, VHD), external data files
 *          and encryption.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include "minivhd/minivhd.h"
#include "qcow2_internal.h"

static int
is_absolute_path(const char *p)
{
    return (p[0] == '/') || (p[0] == '\\') || (isalpha((unsigned char) p[0]) && (p[1] == ':'));
}

/* Resolves name against the directory that holds base. */
char *
qcow2_resolve_relative(const char *base, const char *name)
{
    const char *slash = NULL;
    size_t      dir_len;
    char       *path;

    if (is_absolute_path(name))
        return qcow2_strdup(name);

    for (const char *p = base; *p; p++) {
        if ((*p == '/') || (*p == '\\'))
            slash = p;
    }
    if (!slash)
        return qcow2_strdup(name);

    dir_len = (size_t) (slash - base) + 1;
    path    = (char *) malloc(dir_len + strlen(name) + 1);
    if (path) {
        memcpy(path, base, dir_len);
        strcpy(path + dir_len, name);
    }
    return path;
}

/* Strips the "file:" protocol prefix; returns NULL for other protocols
   and for JSON descriptions, which name no local file. */
const char *
qcow2_backing_file_name(const char *name)
{
    if (!strncmp(name, "file:", 5))
        return name + 5;
    if (!strncmp(name, "json:", 5) || strstr(name, "://"))
        return NULL;
    return name;
}

static qcow2_t *open_internal(const char *path, const qcow2_open_options_t *options, int depth, int *error);

/* Backing files. */

void
qcow2_close_backing(qcow2_t *q)
{
    if (q->backing)
        qcow2_free(q->backing);
    if (q->backing_fp)
        fclose(q->backing_fp);
    if (q->backing_vhd)
        mvhd_close((MVHDMeta *) q->backing_vhd);
    free(q->backing_name);
    free(q->backing_path);
    free(q->backing_format);
    q->backing         = NULL;
    q->backing_fp      = NULL;
    q->backing_vhd     = NULL;
    q->backing_name    = NULL;
    q->backing_path    = NULL;
    q->backing_format  = NULL;
    q->backing_type    = BACKING_NONE;
    q->backing_size    = 0;
    q->backing_missing = 0;
}

static int
probe_format(const char *path, char *format, size_t size)
{
    FILE *fp = plat_fopen(path, "rb");

    if (!fp)
        return QCOW2_ERR_BACKING;
    if (qcow2_check_signature(fp))
        snprintf(format, size, "qcow2");
    else if (mvhd_file_is_vhd(fp))
        snprintf(format, size, "vpc");
    else
        snprintf(format, size, "raw");
    fclose(fp);
    return QCOW2_OK;
}

int
qcow2_open_backing(qcow2_t *q, const char *name, const char *format, int depth)
{
    const char          *file = qcow2_backing_file_name(name);
    qcow2_open_options_t options;
    char                 probed[8];
    int                  error = QCOW2_OK;
    int64_t              size;

    q->backing_name = qcow2_strdup(name);
    if (!q->backing_name)
        return QCOW2_ERR_NO_MEMORY;
    if (!file) {
        pclog("QCOW2: %s: backing file '%s' is not a local file\n", q->path, name);
        return QCOW2_ERR_UNSUPPORTED;
    }

    q->backing_path = qcow2_resolve_relative(q->path, file);
    if (!q->backing_path)
        return QCOW2_ERR_NO_MEMORY;

    if (depth + 1 > QCOW2_MAX_BACKING_DEPTH) {
        pclog("QCOW2: %s: backing chain is longer than %d images\n", q->path, QCOW2_MAX_BACKING_DEPTH);
        return QCOW2_ERR_BACKING;
    }

    /* Without the format extension the format is probed by signature, as
       QEMU used to do. A raw image whose first sector happens to look like
       a QCOW2 header is read as QCOW2; it is still only read. */
    if (!format || !format[0]) {
        error = probe_format(q->backing_path, probed, sizeof(probed));
        if (error != QCOW2_OK) {
            pclog("QCOW2: %s: cannot open backing file '%s'\n", q->path, q->backing_path);
            return error;
        }
        format = probed;
    }
    q->backing_format = qcow2_strdup(format);
    if (!q->backing_format)
        return QCOW2_ERR_NO_MEMORY;

    if (!strcmp(format, "qcow2")) {
        options           = q->options;
        options.read_only = 1;
        q->backing        = open_internal(q->backing_path, &options, depth + 1, &error);
        if (!q->backing) {
            pclog("QCOW2: %s: cannot open backing file '%s': %s\n", q->path, q->backing_path, qcow2_strerror(error));
            return ((error == QCOW2_ERR_NO_MEMORY) || (error == QCOW2_ERR_PASSPHRASE)) ? error : QCOW2_ERR_BACKING;
        }
        q->backing_type = BACKING_QCOW2;
    } else if (!strcmp(format, "raw")) {
        q->backing_fp = plat_fopen(q->backing_path, "rb");
        if (!q->backing_fp) {
            pclog("QCOW2: %s: cannot open backing file '%s'\n", q->path, q->backing_path);
            return QCOW2_ERR_BACKING;
        }
        size = qcow2_file_length(q->backing_fp);
        if (size < 0)
            return QCOW2_ERR_BACKING;
        q->backing_size = (uint64_t) size;
        q->backing_type = BACKING_RAW;
    } else if (!strcmp(format, "vpc")) {
        /* QEMU's name for VHD. The footer's current size is the disk size. */
        int       vhd_error = 0;
        MVHDMeta *vhd       = mvhd_open(q->backing_path, true, &vhd_error);

        if (!vhd) {
            pclog("QCOW2: %s: cannot open VHD backing file '%s': %s\n", q->path, q->backing_path,
                  mvhd_strerr((MVHDError) vhd_error));
            return QCOW2_ERR_BACKING;
        }
        q->backing_vhd  = vhd;
        q->backing_size = mvhd_get_current_size(vhd);
        q->backing_type = BACKING_VHD;
    } else {
        pclog("QCOW2: %s: backing file format '%s' is not supported\n", q->path, format);
        return QCOW2_ERR_UNSUPPORTED;
    }

    return QCOW2_OK;
}

static int
vhd_read(qcow2_t *q, uint64_t offset, uint8_t *buffer, size_t length)
{
    MVHDMeta *vhd = (MVHDMeta *) q->backing_vhd;
    uint8_t   sector[512];

    while (length) {
        const uint64_t lba  = offset >> 9;
        const size_t   head = (size_t) (offset & 511u);

        if (!head && (length >= 512)) {
            size_t count = length >> 9;

            if (count > 0x10000)
                count = 0x10000;
            if (mvhd_read_sectors(vhd, (uint32_t) lba, (int) count, buffer) != 0)
                return QCOW2_ERR_IO;
            buffer += count << 9;
            offset += (uint64_t) count << 9;
            length -= count << 9;
        } else {
            const size_t n = ((512 - head) < length) ? (512 - head) : length;

            if (mvhd_read_sectors(vhd, (uint32_t) lba, 1, sector) != 0)
                return QCOW2_ERR_IO;
            memcpy(buffer, sector + head, n);
            buffer += n;
            offset += n;
            length -= n;
        }
    }
    return QCOW2_OK;
}

int
qcow2_backing_read(qcow2_t *q, uint64_t guest, uint8_t *buffer, size_t length)
{
    const uint64_t size  = qcow2_backing_size(q);
    size_t         avail = 0;
    int            ret   = QCOW2_OK;

    if (q->backing_missing)
        return QCOW2_ERR_BACKING;

    if (guest < size)
        avail = ((size - guest) < length) ? (size_t) (size - guest) : length;

    if (avail) {
        switch (q->backing_type) {
            case BACKING_QCOW2:
                ret = qcow2_read(q->backing, guest, buffer, avail);
                break;
            case BACKING_VHD:
                ret = vhd_read(q, guest, buffer, avail);
                break;
            default:
                ret = qcow2_file_read(q->backing_fp, guest, buffer, avail);
                break;
        }
    }
    if (ret == QCOW2_OK)
        memset(buffer + avail, 0, length - avail);
    return ret;
}

/* External data files. */

/* Whether path (resolved) names a file directly in the directory of image. */
static int
in_image_directory(const char *image, const char *path)
{
    const char *slash = NULL;
    size_t      dir_len;
    const char *rest;

    for (const char *p = image; *p; p++) {
        if ((*p == '/') || (*p == '\\'))
            slash = p;
    }
    dir_len = slash ? (size_t) (slash - image) + 1 : 0;
    if (strncmp(image, path, dir_len))
        return 0;
    rest = path + dir_len;
    return *rest && !strchr(rest, '/') && !strchr(rest, '\\') && strcmp(rest, ".") && strcmp(rest, "..")
        && (dir_len || !is_absolute_path(rest));
}

static int
open_data_file(qcow2_t *q)
{
    const char *file;

    if (!q->data_name) {
        pclog("QCOW2: %s: the external data file is not named in the image\n", q->path);
        return QCOW2_ERR_DATA_FILE;
    }
    file = qcow2_backing_file_name(q->data_name);
    if (!file || !*file) {
        pclog("QCOW2: %s: data file '%s' is not a local file\n", q->path, q->data_name);
        return QCOW2_ERR_UNSUPPORTED;
    }
    q->data_path = qcow2_resolve_relative(q->path, file);
    if (!q->data_path)
        return QCOW2_ERR_NO_MEMORY;

    /* A crafted image must not get to write to any host file it names. */
    if (!in_image_directory(q->path, q->data_path)) {
        if (!q->options.allow_data_file || !q->options.allow_data_file(q->options.opaque, q->path, q->data_path)) {
            pclog("QCOW2: %s: data file '%s' is outside the image's directory and was not allowed\n", q->path, q->data_path);
            return QCOW2_ERR_DATA_FILE;
        }
    }

    q->data_fp = plat_fopen(q->data_path, q->read_only ? "rb" : "rb+");
    if (!q->data_fp) {
        pclog("QCOW2: %s: cannot open data file '%s'\n", q->path, q->data_path);
        return QCOW2_ERR_DATA_FILE;
    }
    return QCOW2_OK;
}

/* Encryption. */

static int
open_crypto(qcow2_t *q)
{
    char     passphrase[QCOW2_MAX_PASSPHRASE];
    uint8_t *area = NULL;
    int      ret  = QCOW2_ERR_PASSPHRASE;

    if (q->crypt_method == CRYPT_LUKS) {
        if (!q->crypt_offset || (q->crypt_offset & (q->cluster_size - 1)) || !q->crypt_length
            || (q->crypt_offset + q->crypt_length > QCOW2_MAX_HOST_OFFSET)) {
            pclog("QCOW2: %s: missing or invalid encryption header\n", q->path);
            return QCOW2_ERR_CORRUPT;
        }
        if (q->crypt_length > QCOW2_MAX_CRYPT_HEADER)
            return QCOW2_ERR_TOO_LARGE;
        area = (uint8_t *) malloc((size_t) q->crypt_length);
        if (!area)
            return QCOW2_ERR_NO_MEMORY;
        ret = qcow2_file_read(q->fp, q->crypt_offset, area, (size_t) q->crypt_length);
        if (ret != QCOW2_OK) {
            free(area);
            return ret;
        }
        ret = QCOW2_ERR_PASSPHRASE;
    }

    /* Ask up to three times. */
    for (int attempt = 0; (attempt < 3) && (ret == QCOW2_ERR_PASSPHRASE); attempt++) {
        int length = -1;

        if (q->options.get_passphrase)
            length = q->options.get_passphrase(q->options.opaque, q->path, passphrase, sizeof(passphrase));
        if ((length < 0) || ((size_t) length > sizeof(passphrase)))
            break;

        if (q->crypt_method == CRYPT_LUKS)
            ret = qcow2_crypto_open_luks(area, (size_t) q->crypt_length, passphrase, (size_t) length, &q->crypto);
        else
            ret = qcow2_crypto_open_aes(passphrase, (size_t) length, &q->crypto);
        memset(passphrase, 0, sizeof(passphrase));
        if (ret == QCOW2_ERR_PASSPHRASE)
            pclog("QCOW2: %s: wrong passphrase\n", q->path);
    }

    if (area) {
        memset(area, 0, (size_t) q->crypt_length);
        free(area);
    }
    if (ret == QCOW2_ERR_UNSUPPORTED)
        pclog("QCOW2: %s: the image's cipher is not supported\n", q->path);
    return ret;
}

/* Header extensions. */

static int
parse_header_extensions(qcow2_t *q, const uint8_t *c0, uint64_t start, uint64_t end, char *format, size_t format_size)
{
    uint64_t offset = start;

    while (offset + 8 <= end) {
        const uint32_t type   = qcow2_be32(c0 + offset);
        const uint32_t length = qcow2_be32(c0 + offset + 4);
        int            ret;

        offset += 8;
        if (type == EXT_END)
            break;
        if (length > end - offset) {
            pclog("QCOW2: %s: header extension %08x is too large\n", q->path, type);
            return QCOW2_ERR_CORRUPT;
        }

        switch (type) {
            case EXT_BACKING_FORMAT:
                if (length >= format_size)
                    return QCOW2_ERR_UNSUPPORTED;
                memcpy(format, c0 + offset, length);
                format[length] = '\0';
                break;

            case EXT_DATA_FILE:
                free(q->data_name);
                q->data_name = (char *) malloc((size_t) length + 1);
                if (!q->data_name)
                    return QCOW2_ERR_NO_MEMORY;
                memcpy(q->data_name, c0 + offset, length);
                q->data_name[length] = '\0';
                break;

            case EXT_CRYPTO:
                if (length < 16)
                    return QCOW2_ERR_CORRUPT;
                q->crypt_offset = qcow2_be64(c0 + offset);
                q->crypt_length = qcow2_be64(c0 + offset + 8);
                break;

            case EXT_BITMAPS:
                ret = qcow2_bitmaps_load(q, c0 + offset, length);
                if (ret != QCOW2_OK)
                    return ret;
                break;

            default:
                /* Feature names are informative; unknown extensions are
                   ignored, as specified. */
                break;
        }

        offset += ((uint64_t) length + 7) & ~7ULL;
    }

    return QCOW2_OK;
}

/* Rewrites the header extensions and the backing file name; the rest of
   the header and unknown extensions are kept. Everything lives in cluster
   0 and is written at once. */
int
qcow2_write_header_extensions(qcow2_t *q, const char *backing_name, const char *backing_format)
{
    const uint64_t cs       = q->cluster_size;
    uint8_t       *c0       = (uint8_t *) malloc((size_t) cs);
    uint8_t       *out      = (uint8_t *) calloc(1, (size_t) cs);
    const size_t   name_len = backing_name ? strlen(backing_name) : 0;
    uint8_t        bitmaps_ext[24];
    int            bitmaps;
    uint64_t       backing_offset;
    uint64_t       offset;
    uint64_t       end;
    uint64_t       pos;
    int            ret;

    if (!c0 || !out) {
        free(c0);
        free(out);
        return QCOW2_ERR_NO_MEMORY;
    }
    ret = qcow2_file_read(q->fp, 0, c0, (size_t) cs);
    if (ret != QCOW2_OK)
        goto done;

    memcpy(out, c0, q->header_length);
    backing_offset = qcow2_be64(c0 + H_BACKING_OFFSET);
    end            = backing_offset ? backing_offset : cs;
    pos            = q->header_length;
    offset         = q->header_length;

    if (backing_format && backing_format[0]) {
        const uint32_t len = (uint32_t) strlen(backing_format);

        qcow2_put_be32(out + pos, EXT_BACKING_FORMAT);
        qcow2_put_be32(out + pos + 4, len);
        memcpy(out + pos + 8, backing_format, len);
        pos += 8 + ((len + 7u) & ~7u);
    }

    /* The bitmaps extension describes the current directory. */
    bitmaps = qcow2_bitmaps_extension(q, bitmaps_ext);
    if (bitmaps > 0) {
        qcow2_put_be32(out + pos, EXT_BITMAPS);
        qcow2_put_be32(out + pos + 4, sizeof(bitmaps_ext));
        memcpy(out + pos + 8, bitmaps_ext, sizeof(bitmaps_ext));
        pos += 8 + sizeof(bitmaps_ext);
    }

    while (offset + 8 <= end) {
        const uint32_t type   = qcow2_be32(c0 + offset);
        const uint32_t length = qcow2_be32(c0 + offset + 4);
        const uint64_t total  = 8 + (((uint64_t) length + 7) & ~7ULL);

        if ((type == EXT_END) || (offset + total > end))
            break;
        if ((type != EXT_BACKING_FORMAT) && ((type != EXT_BITMAPS) || (bitmaps < 0))) {
            if (pos + total + 8 > cs) {
                ret = QCOW2_ERR_TOO_LARGE;
                goto done;
            }
            memcpy(out + pos, c0 + offset, (size_t) total);
            pos += total;
        }
        offset += total;
    }
    pos += 8; /* End of the extensions, already zero. */

    if (name_len) {
        if ((name_len > QCOW2_MAX_BACKING_NAME) || (pos + name_len > cs)) {
            ret = QCOW2_ERR_TOO_LARGE;
            goto done;
        }
        memcpy(out + pos, backing_name, name_len);
        qcow2_put_be64(out + H_BACKING_OFFSET, pos);
        qcow2_put_be32(out + H_BACKING_SIZE, (uint32_t) name_len);
        pos += name_len;
    } else {
        qcow2_put_be64(out + H_BACKING_OFFSET, 0);
        qcow2_put_be32(out + H_BACKING_SIZE, 0);
    }

    ret = qcow2_q_write(q, 0, out, (size_t) pos);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);

done:
    free(c0);
    free(out);
    return ret;
}

/* Opening. */

static qcow2_t *
open_internal(const char *path, const qcow2_open_options_t *options, int depth, int *error)
{
    uint8_t  hdr[QCOW2_NEW_HEADER_LENGTH] = { 0 };
    uint8_t *c0                           = NULL;
    char     format[32]                   = "";
    uint64_t backing_offset;
    uint32_t backing_length;
    uint64_t l2_cover;
    uint64_t required_l1;
    uint64_t autoclear;
    int64_t  length;
    qcow2_t *q;
    int      ret = QCOW2_OK;

    q = (qcow2_t *) calloc(1, sizeof(qcow2_t));
    if (!q) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }

    q->options     = *options;
    q->path        = qcow2_strdup(path);
    q->read_only   = options->read_only;
    q->ro_reason   = options->read_only ? QCOW2_RO_REQUESTED : 0;
    q->safe_writes = options->safe_writes;
    if (!q->path) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }

    q->fp = plat_fopen(path, q->read_only ? "rb" : "rb+");
    if (!q->fp) {
        ret = QCOW2_ERR_OPEN;
        goto fail;
    }

    length = qcow2_file_length(q->fp);
    if (length < 0) {
        ret = QCOW2_ERR_IO;
        goto fail;
    }
    if (length < (int64_t) QCOW2_V2_HEADER_LENGTH) {
        ret = QCOW2_ERR_NOT_QCOW2;
        goto fail;
    }

    ret = qcow2_file_read(q->fp, 0, hdr, sizeof(hdr));
    if (ret != QCOW2_OK)
        goto fail;
    if (qcow2_be32(hdr + H_MAGIC) != QCOW2_MAGIC) {
        ret = QCOW2_ERR_NOT_QCOW2;
        goto fail;
    }

    q->version = qcow2_be32(hdr + H_VERSION);
    if ((q->version != 2) && (q->version != 3)) {
        pclog("QCOW2: %s: version %u is not supported\n", path, q->version);
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }

    backing_offset      = qcow2_be64(hdr + H_BACKING_OFFSET);
    backing_length      = qcow2_be32(hdr + H_BACKING_SIZE);
    q->cluster_bits     = qcow2_be32(hdr + H_CLUSTER_BITS);
    q->size             = qcow2_be64(hdr + H_SIZE);
    q->crypt_method     = qcow2_be32(hdr + H_CRYPT_METHOD);
    q->l1_size          = qcow2_be32(hdr + H_L1_SIZE);
    q->l1_offset        = qcow2_be64(hdr + H_L1_OFFSET);
    q->rt_offset        = qcow2_be64(hdr + H_RT_OFFSET);
    q->rt_clusters      = qcow2_be32(hdr + H_RT_CLUSTERS);
    q->nb_snapshots     = qcow2_be32(hdr + H_NB_SNAPSHOTS);
    q->snapshots_offset = qcow2_be64(hdr + H_SNAPSHOTS_OFFSET);

    if (q->cluster_bits < QCOW2_MIN_CLUSTER_BITS) {
        ret = QCOW2_ERR_CORRUPT;
        goto fail;
    }
    if (q->cluster_bits > QCOW2_MAX_CLUSTER_BITS) {
        pclog("QCOW2: %s: clusters of 2^%u bytes are not supported\n", path, q->cluster_bits);
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }
    q->cluster_size = 1u << q->cluster_bits;

    if (q->crypt_method > CRYPT_LUKS) {
        pclog("QCOW2: %s: encryption method %u is not supported\n", path, q->crypt_method);
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }

    if (q->version == 2) {
        q->header_length  = QCOW2_V2_HEADER_LENGTH;
        q->refcount_order = 4;
    } else {
        q->incompatible   = qcow2_be64(hdr + H_INCOMPATIBLE);
        q->compatible     = qcow2_be64(hdr + H_COMPATIBLE);
        q->autoclear      = qcow2_be64(hdr + H_AUTOCLEAR);
        q->refcount_order = qcow2_be32(hdr + H_REFCOUNT_ORDER);
        q->header_length  = qcow2_be32(hdr + H_HEADER_LENGTH);
        if ((q->header_length < QCOW2_V3_HEADER_LENGTH) || (q->header_length > q->cluster_size) || (q->refcount_order > 6)) {
            ret = QCOW2_ERR_CORRUPT;
            goto fail;
        }
        if (q->header_length > H_COMPRESSION_TYPE)
            q->compression_type = hdr[H_COMPRESSION_TYPE];
    }

    if (q->incompatible & ~INCOMPAT_KNOWN) {
        pclog("QCOW2: %s: unknown incompatible features %016" PRIx64 "\n", path, (uint64_t) (q->incompatible & ~INCOMPAT_KNOWN));
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }
    if ((q->compression_type == COMPRESSION_DEFLATE) == !!(q->incompatible & INCOMPAT_COMPRESSION)) {
        ret = QCOW2_ERR_CORRUPT;
        goto fail;
    }
#ifdef QCOW2_HAVE_ZSTD
    if (q->compression_type > COMPRESSION_ZSTD) {
#else
    if (q->compression_type > COMPRESSION_DEFLATE) {
#endif
        pclog("QCOW2: %s: compression type %u is not supported\n", path, q->compression_type);
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }

    q->extl2          = !!(q->incompatible & INCOMPAT_EXTL2);
    q->l2_entry_bytes = q->extl2 ? 16 : 8;
    q->l2_bits        = q->cluster_bits - (q->extl2 ? 4 : 3);
    q->sc_bits        = q->cluster_bits - (q->extl2 ? 5 : 0);
    q->sc_full        = q->extl2 ? 0xffffffffu : 1u;
    if (q->extl2 && (q->cluster_bits < 14)) {
        /* Subclusters must be at least 512 bytes. */
        ret = QCOW2_ERR_CORRUPT;
        goto fail;
    }

    if (!q->read_only && (q->incompatible & INCOMPAT_CORRUPT)) {
        pclog("QCOW2: %s: image is marked corrupt, opening it read-only\n", path);
        q->read_only = 1;
        q->ro_reason |= QCOW2_RO_CORRUPT;
    }

    l2_cover    = 1ULL << (q->cluster_bits + q->l2_bits);
    required_l1 = qcow2_div_round_up(q->size, l2_cover);
    if ((uint64_t) q->l1_size * 8 > QCOW2_MAX_L1_BYTES) {
        ret = QCOW2_ERR_TOO_LARGE;
        goto fail;
    }
    if ((q->l1_size < required_l1) || (q->l1_offset & (q->cluster_size - 1)) || (q->l1_offset > QCOW2_MAX_HOST_OFFSET)
        || (q->rt_offset > QCOW2_MAX_HOST_OFFSET) || (q->l1_offset + (uint64_t) q->l1_size * 8 > QCOW2_MAX_HOST_OFFSET)
        || !q->rt_clusters || !q->rt_offset || (q->rt_offset & (q->cluster_size - 1))
        || (q->nb_snapshots && (q->snapshots_offset & (q->cluster_size - 1)))) {
        ret = QCOW2_ERR_CORRUPT;
        goto fail;
    }
    if ((uint64_t) q->rt_clusters * q->cluster_size > QCOW2_MAX_REFTABLE_BYTES) {
        ret = QCOW2_ERR_TOO_LARGE;
        goto fail;
    }

    q->rb_bits      = q->cluster_bits + 3 - q->refcount_order;
    q->refcount_max = (q->refcount_order == 6) ? UINT64_MAX : ((1ULL << (1u << q->refcount_order)) - 1);

    c0 = (uint8_t *) malloc(q->cluster_size);
    if (!c0) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }
    ret = qcow2_file_read(q->fp, 0, c0, q->cluster_size);
    if (ret != QCOW2_OK)
        goto fail;

    if (backing_offset > q->cluster_size) {
        ret = QCOW2_ERR_CORRUPT;
        goto fail;
    }
    ret = parse_header_extensions(q, c0, q->header_length, backing_offset ? backing_offset : q->cluster_size, format,
                                  sizeof(format));
    if (ret != QCOW2_OK)
        goto fail;

    q->cow_buf    = (uint8_t *) malloc(q->cluster_size);
    q->comp_buf   = (uint8_t *) malloc((size_t) q->cluster_size * 2);
    q->decomp_buf = (uint8_t *) malloc(q->cluster_size);
    q->zero_buf   = (uint8_t *) calloc(1, q->cluster_size);
    q->crypt_buf  = (uint8_t *) malloc(q->cluster_size);
    if (!q->cow_buf || !q->comp_buf || !q->decomp_buf || !q->zero_buf || !q->crypt_buf) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }

    if (q->incompatible & INCOMPAT_DATA_FILE) {
        q->data_raw = !!(q->autoclear & AUTOCLEAR_DATA_RAW);
        if (q->nb_snapshots) {
            pclog("QCOW2: %s: an image with an external data file cannot have snapshots\n", path);
            ret = QCOW2_ERR_CORRUPT;
            goto fail;
        }
        if (q->data_raw && backing_length) {
            pclog("QCOW2: %s: a raw external data file cannot have a backing file\n", path);
            ret = QCOW2_ERR_CORRUPT;
            goto fail;
        }
        ret = open_data_file(q);
        if (ret != QCOW2_OK)
            goto fail;
    } else {
        free(q->data_name);
        q->data_name = NULL;
    }

    if (q->crypt_method) {
        ret = open_crypto(q);
        if (ret != QCOW2_OK)
            goto fail;
    } else if (q->crypt_offset) {
        ret = QCOW2_ERR_CORRUPT; /* The extension needs a method that uses it. */
        goto fail;
    }

    if (backing_offset && backing_length) {
        char name[QCOW2_MAX_BACKING_NAME + 1];

        if ((backing_length > QCOW2_MAX_BACKING_NAME) || (backing_offset + backing_length > q->cluster_size)) {
            ret = QCOW2_ERR_CORRUPT;
            goto fail;
        }
        memcpy(name, c0 + backing_offset, backing_length);
        name[backing_length] = '\0';
        if (options->skip_backing) {
            q->backing_name    = qcow2_strdup(name);
            q->backing_format  = format[0] ? qcow2_strdup(format) : NULL;
            q->backing_missing = 1;
            ret                = q->backing_name ? QCOW2_OK : QCOW2_ERR_NO_MEMORY;
        } else
            ret = qcow2_open_backing(q, name, format, depth);
        if (ret != QCOW2_OK)
            goto fail;
    }

    q->rt_entries = (uint64_t) q->rt_clusters * (q->cluster_size / 8);
    ret           = qcow2_load_table(q, q->l1_offset, q->l1_size, &q->l1);
    if (ret == QCOW2_OK)
        ret = qcow2_load_table(q, q->rt_offset, q->rt_entries, &q->rt);
    if (ret == QCOW2_OK)
        ret = qcow2_snapshots_load(q);
    if (ret != QCOW2_OK)
        goto fail;

    q->free_hint = q->cluster_size;

    /* Stale reference counts (QEMU's lazy refcounts) are rebuilt before
       anything is allocated; if that fails the image stays read-only. */
    if (q->incompatible & INCOMPAT_DIRTY) {
        if (q->read_only)
            q->ro_reason |= (q->ro_reason & QCOW2_RO_REQUESTED) ? 0 : QCOW2_RO_DIRTY;
        else if (qcow2_rebuild_if_dirty(q) != QCOW2_OK) {
            pclog("QCOW2: %s: image has stale reference counts that could not be repaired, opening it read-only\n", path);
            q->read_only = 1;
            q->ro_reason |= QCOW2_RO_DIRTY;
        }
    }

    if (!q->read_only) {
        /* Autoclear bits describe data that every writer must maintain:
           keep those this session maintains, clear the others. */
        if ((q->autoclear & AUTOCLEAR_BITMAPS) && (qcow2_bitmaps_start(q) != QCOW2_OK))
            q->bitmaps_tracked = 0;
        autoclear = q->autoclear & ((q->bitmaps_tracked ? AUTOCLEAR_BITMAPS : 0) | (q->data_raw ? AUTOCLEAR_DATA_RAW : 0));
        if (autoclear != q->autoclear) {
            uint8_t field[8];

            q->autoclear = autoclear;
            qcow2_put_be64(field, autoclear);
            ret = qcow2_q_write(q, H_AUTOCLEAR, field, sizeof(field));
            if (ret == QCOW2_OK)
                ret = qcow2_q_flush(q);
            if (ret != QCOW2_OK)
                goto fail;
        }
    }

    qcow2_log("QCOW2: %s: v%u, %" PRIu64 " bytes, %u-byte clusters, %u-bit refcounts, %u snapshots%s%s\n", path,
              q->version, q->size, q->cluster_size, 1u << q->refcount_order, q->nb_snapshots,
              q->backing_path ? ", backing file " : "", q->backing_path ? q->backing_path : "");

    free(c0);
    if (error)
        *error = QCOW2_OK;
    return q;

fail:
    free(c0);
    qcow2_free(q);
    if (error)
        *error = ret;
    return NULL;
}

qcow2_t *
qcow2_open_ex(const char *path, const qcow2_open_options_t *options, int *error)
{
    qcow2_open_options_t defaults;

    if (!path || !*path) {
        if (error)
            *error = QCOW2_ERR_INVALID_PARAM;
        return NULL;
    }
    if (!options) {
        memset(&defaults, 0, sizeof(defaults));
        options = &defaults;
    }
    return open_internal(path, options, 0, error);
}

qcow2_t *
qcow2_open(const char *path, int read_only, int *error)
{
    qcow2_open_options_t options;

    memset(&options, 0, sizeof(options));
    options.read_only = read_only;
    return qcow2_open_ex(path, &options, error);
}

void
qcow2_free(qcow2_t *q)
{
    if (!q)
        return;

    qcow2_cache_free(&q->l2_cache);
    qcow2_cache_free(&q->rb_cache);
    qcow2_snapshots_free(q);
    qcow2_bitmaps_free(q);
    free(q->l1);
    free(q->rt);
    free(q->cow_buf);
    free(q->comp_buf);
    free(q->decomp_buf);
    free(q->zero_buf);
    free(q->crypt_buf);
#ifdef QCOW2_HAVE_ZSTD
    if (q->zstd)
        ZSTD_freeDCtx(q->zstd);
#endif
    qcow2_crypto_free(q->crypto);
    qcow2_close_backing(q);
    if (q->data_fp)
        fclose(q->data_fp);
    free(q->data_name);
    free(q->data_path);
    if (q->fp)
        fclose(q->fp);
    free(q->path);
    free(q);
}

void
qcow2_close(qcow2_t *q)
{
    if (!q)
        return;
    if (!q->read_only) {
        (void) qcow2_bitmaps_store(q);
        (void) qcow2_trim_file(q);
        (void) qcow2_sync(q);
    } else if (q->fp)
        fflush(q->fp);
    qcow2_free(q);
}

int
qcow2_check_signature(FILE *fp)
{
    uint8_t       magic[4];
    int           ok  = 0;
    const int64_t pos = (int64_t) ftello64(fp);

    if (pos < 0)
        return 0;
    if (fread(magic, 1, sizeof(magic), fp) == sizeof(magic))
        ok = (qcow2_be32(magic) == QCOW2_MAGIC);
    clearerr(fp);
    fseeko64(fp, pos, SEEK_SET);
    return ok;
}

int
qcow2_file_is_qcow2(const char *path)
{
    FILE *fp;
    int   ok;

    if (!path || !*path)
        return 0;
    fp = plat_fopen(path, "rb");
    if (!fp)
        return 0;
    ok = qcow2_check_signature(fp);
    fclose(fp);
    return ok;
}

void
qcow2_get_info(const qcow2_t *q, qcow2_info_t *info)
{
    memset(info, 0, sizeof(*info));
    if (!q)
        return;

    info->version          = (int) q->version;
    info->size             = q->size;
    info->cluster_size     = q->cluster_size;
    info->refcount_bits    = 1 << q->refcount_order;
    info->extended_l2      = q->extl2;
    info->compression_type = q->compression_type;
    info->snapshots        = q->nb_snapshots;
    info->bitmaps          = q->nb_bitmaps;
    info->bitmaps_kept     = q->bitmaps_tracked;
    if (q->crypt_method == CRYPT_AES)
        info->encryption = "aes";
    else if (q->crypt_method == CRYPT_LUKS)
        info->encryption = q->crypto ? qcow2_crypto_describe(q->crypto) : "luks";
    info->data_file      = q->data_path;
    info->data_file_raw  = q->data_raw;
    info->backing_name   = q->backing_name;
    info->backing_path   = q->backing_path;
    info->backing_format = q->backing_format;
    info->file_size      = (uint64_t) qcow2_file_length(q->fp);
}

/* Creation. */

static const struct {
    uint8_t     type;
    uint8_t     bit;
    const char *name;
} feature_names[] = {
    { 0, 0, "dirty bit"           },
    { 0, 1, "corrupt bit"         },
    { 0, 2, "external data file"  },
    { 0, 3, "compression type"    },
    { 0, 4, "extended L2 entries" },
    { 1, 0, "lazy refcounts"      },
    { 2, 0, "bitmaps"             },
    { 2, 1, "raw external data"   },
};

#define FEATURE_NAME_ENTRY 48u
#define FEATURE_NAMES      (sizeof(feature_names) / sizeof(feature_names[0]))

/* Opens a prospective backing file to find its format and size. */
static int
probe_backing(const char *image_path, const char *name, char *format, size_t format_size, uint64_t *size)
{
    const char          *file = qcow2_backing_file_name(name);
    qcow2_open_options_t options;
    char                *path;
    int                  ret = QCOW2_OK;

    if (!file)
        return QCOW2_ERR_UNSUPPORTED;
    path = qcow2_resolve_relative(image_path, file);
    if (!path)
        return QCOW2_ERR_NO_MEMORY;

    ret = probe_format(path, format, format_size);
    if ((ret == QCOW2_OK) && !strcmp(format, "qcow2")) {
        int      error;
        qcow2_t *b;

        memset(&options, 0, sizeof(options));
        options.read_only = 1;
        b                 = open_internal(path, &options, 1, &error);
        if (b) {
            *size = b->size;
            qcow2_free(b);
        } else
            ret = ((error == QCOW2_ERR_NO_MEMORY) || (error == QCOW2_ERR_UNSUPPORTED)) ? error : QCOW2_ERR_BACKING;
    } else if ((ret == QCOW2_OK) && !strcmp(format, "vpc")) {
        int       vhd_error = 0;
        MVHDMeta *vhd       = mvhd_open(path, true, &vhd_error);

        if (vhd) {
            *size = mvhd_get_current_size(vhd);
            mvhd_close(vhd);
        } else
            ret = QCOW2_ERR_BACKING;
    } else if (ret == QCOW2_OK) {
        FILE   *fp = plat_fopen(path, "rb");
        int64_t length;

        if (!fp)
            ret = QCOW2_ERR_BACKING;
        else {
            length = qcow2_file_length(fp);
            fclose(fp);
            if (length < 0)
                ret = QCOW2_ERR_BACKING;
            else
                *size = (uint64_t) length;
        }
    }

    free(path);
    return ret;
}

int
qcow2_create(const qcow2_create_params_t *params)
{
    qcow2_t  rc; /* Only refcount_order is used, for qcow2_rb_set(). */
    uint64_t cs;
    uint32_t cluster_bits = 0;
    uint32_t refcount_order;
    uint32_t version;
    uint32_t l2_entry_bytes;
    uint64_t size;
    uint64_t l1_size;
    uint64_t l1_clusters;
    uint64_t l2_count = 0;
    uint64_t rb_entries;
    uint64_t rt_clusters = 1;
    uint64_t rb_count    = 0;
    uint64_t total;
    uint64_t rt_offset;
    uint64_t rb_offset;
    uint64_t l1_offset;
    uint64_t l2_offset;
    uint64_t header_length;
    uint64_t ext;
    uint64_t incompatible = 0;
    size_t   name_len     = 0;
    char     format[8]    = "";
    uint8_t *buf          = NULL;
    FILE    *fp           = NULL;
    int      ret          = QCOW2_OK;

    if (!params || !params->path || !*params->path)
        return QCOW2_ERR_INVALID_PARAM;

    cs = params->cluster_size ? params->cluster_size : QCOW2_DEFAULT_CLUSTER_SIZE;
    if ((cs < QCOW2_MIN_CLUSTER_SIZE) || (cs > QCOW2_MAX_CLUSTER_SIZE) || (cs & (cs - 1)))
        return QCOW2_ERR_INVALID_PARAM;
    while ((1ULL << cluster_bits) < cs)
        cluster_bits++;

    version = (params->version == 2) ? 2 : 3;
    if (params->version && (params->version != 2) && (params->version != 3))
        return QCOW2_ERR_INVALID_PARAM;
    if ((version == 2) && (params->extended_l2 || params->compression_type || (params->refcount_bits && (params->refcount_bits != 16))))
        return QCOW2_ERR_INVALID_PARAM;
    if (params->extended_l2 && (cs < 16384))
        return QCOW2_ERR_INVALID_PARAM;
#ifdef QCOW2_HAVE_ZSTD
    if ((params->compression_type < 0) || (params->compression_type > 1))
#else
    if (params->compression_type)
#endif
        return QCOW2_ERR_INVALID_PARAM;

    refcount_order = QCOW2_NEW_REFCOUNT_ORDER;
    if (params->refcount_bits) {
        for (refcount_order = 0; (refcount_order <= 6) && ((1 << refcount_order) != params->refcount_bits); refcount_order++)
            ;
        if (refcount_order > 6)
            return QCOW2_ERR_INVALID_PARAM;
    }
    memset(&rc, 0, sizeof(rc));
    rc.refcount_order = refcount_order;

    if (params->extended_l2)
        incompatible |= INCOMPAT_EXTL2;
    if (params->compression_type)
        incompatible |= INCOMPAT_COMPRESSION;
    l2_entry_bytes = params->extended_l2 ? 16 : 8;
    header_length  = (version == 2) ? QCOW2_V2_HEADER_LENGTH : QCOW2_NEW_HEADER_LENGTH;

    size = params->size;
    if (params->backing_file && params->backing_file[0]) {
        uint64_t backing_size = 0;

        name_len = strlen(params->backing_file);
        if (name_len > QCOW2_MAX_BACKING_NAME)
            return QCOW2_ERR_TOO_LARGE;
        ret = probe_backing(params->path, params->backing_file, format, sizeof(format), &backing_size);
        if (ret != QCOW2_OK)
            return ret;
        if (!size)
            size = (backing_size + 511u) & ~511ULL;
    }
    if (!size || (size & 511u))
        return QCOW2_ERR_INVALID_PARAM;

    l1_size = qcow2_div_round_up(size, cs * (cs / l2_entry_bytes));
    if (l1_size * 8 > QCOW2_MAX_L1_BYTES)
        return QCOW2_ERR_TOO_LARGE;
    l1_clusters = qcow2_div_round_up(l1_size * 8, cs);
    if (params->preallocate_metadata)
        l2_count = l1_size;

    /* Size the refcount structures so that they cover every metadata
       cluster, themselves included. */
    rb_entries = cs * 8 / (1u << refcount_order);
    for (;;) {
        const uint64_t need_rb = qcow2_div_round_up(1 + rt_clusters + rb_count + l1_clusters + l2_count, rb_entries);
        uint64_t       need_rt = qcow2_div_round_up(need_rb * 8, cs);

        if (!need_rt)
            need_rt = 1;
        if ((need_rb == rb_count) && (need_rt == rt_clusters))
            break;
        rb_count    = need_rb;
        rt_clusters = need_rt;
    }
    if (rt_clusters * cs > QCOW2_MAX_REFTABLE_BYTES)
        return QCOW2_ERR_TOO_LARGE;

    total     = 1 + rt_clusters + rb_count + l1_clusters + l2_count;
    rt_offset = cs;
    rb_offset = rt_offset + rt_clusters * cs;
    l1_offset = rb_offset + rb_count * cs;
    l2_offset = l1_offset + l1_clusters * cs;

    buf = (uint8_t *) calloc(1, (size_t) cs);
    if (!buf)
        return QCOW2_ERR_NO_MEMORY;

    qcow2_put_be32(buf + H_MAGIC, QCOW2_MAGIC);
    qcow2_put_be32(buf + H_VERSION, version);
    qcow2_put_be32(buf + H_CLUSTER_BITS, cluster_bits);
    qcow2_put_be64(buf + H_SIZE, size);
    qcow2_put_be32(buf + H_L1_SIZE, (uint32_t) l1_size);
    qcow2_put_be64(buf + H_L1_OFFSET, l1_offset);
    qcow2_put_be64(buf + H_RT_OFFSET, rt_offset);
    qcow2_put_be32(buf + H_RT_CLUSTERS, (uint32_t) rt_clusters);
    if (version >= 3) {
        qcow2_put_be64(buf + H_INCOMPATIBLE, incompatible);
        qcow2_put_be32(buf + H_REFCOUNT_ORDER, refcount_order);
        qcow2_put_be32(buf + H_HEADER_LENGTH, (uint32_t) header_length);
        buf[H_COMPRESSION_TYPE] = (uint8_t) params->compression_type;
    }

    ext = header_length;
    if (name_len) {
        const uint32_t len = (uint32_t) strlen(format);

        qcow2_put_be32(buf + ext, EXT_BACKING_FORMAT);
        qcow2_put_be32(buf + ext + 4, len);
        memcpy(buf + ext + 8, format, len);
        ext += 8 + ((len + 7u) & ~7u);
    }
    /* The feature name table is optional; it is left out when the header
       cluster has no room for it, and from version 2 images. */
    if ((version >= 3) && (ext + 8 + FEATURE_NAMES * FEATURE_NAME_ENTRY + 8 + name_len <= cs)) {
        qcow2_put_be32(buf + ext, EXT_FEATURE_TABLE);
        qcow2_put_be32(buf + ext + 4, (uint32_t) (FEATURE_NAMES * FEATURE_NAME_ENTRY));
        ext += 8;
        for (size_t i = 0; i < FEATURE_NAMES; i++) {
            buf[ext]     = feature_names[i].type;
            buf[ext + 1] = feature_names[i].bit;
            memcpy(buf + ext + 2, feature_names[i].name, strlen(feature_names[i].name));
            ext += FEATURE_NAME_ENTRY;
        }
    }
    ext += 8; /* End of the header extensions, already zero. */

    if (name_len) {
        if (ext + name_len > cs) {
            free(buf);
            return QCOW2_ERR_TOO_LARGE;
        }
        qcow2_put_be64(buf + H_BACKING_OFFSET, ext);
        qcow2_put_be32(buf + H_BACKING_SIZE, (uint32_t) name_len);
        memcpy(buf + ext, params->backing_file, name_len);
    }

    errno = 0;
    fp    = plat_fopen(params->path, params->exclusive ? "w+bx" : "wb+");
    if (!fp) {
        free(buf);
        return (params->exclusive && (errno == EEXIST)) ? QCOW2_ERR_EXISTS : QCOW2_ERR_OPEN;
    }

    /* Space the image skips over (unallocated clusters, unwritten
       subclusters) stays unallocated on Windows too. */
    (void) qcow2_file_make_sparse(fp);

    ret = qcow2_file_write(fp, 0, buf, (size_t) cs);
    free(buf);
    buf = NULL;

    if (ret == QCOW2_OK) {
        buf = (uint8_t *) calloc((size_t) rt_clusters, (size_t) cs);
        if (!buf)
            ret = QCOW2_ERR_NO_MEMORY;
        for (uint64_t i = 0; (ret == QCOW2_OK) && (i < rb_count); i++)
            qcow2_put_be64(buf + i * 8, rb_offset + i * cs);
        if (ret == QCOW2_OK)
            ret = qcow2_file_write(fp, rt_offset, buf, (size_t) (rt_clusters * cs));
        free(buf);
        buf = NULL;
    }

    if (ret == QCOW2_OK) {
        buf = (uint8_t *) calloc((size_t) rb_count, (size_t) cs);
        if (!buf)
            ret = QCOW2_ERR_NO_MEMORY;
        for (uint64_t i = 0; (ret == QCOW2_OK) && (i < total); i++)
            qcow2_rb_set(&rc, buf, i, 1);
        if (ret == QCOW2_OK)
            ret = qcow2_file_write(fp, rb_offset, buf, (size_t) (rb_count * cs));
        free(buf);
        buf = NULL;
    }

    if (ret == QCOW2_OK) {
        buf = (uint8_t *) calloc((size_t) l1_clusters, (size_t) cs);
        if (!buf)
            ret = QCOW2_ERR_NO_MEMORY;
        for (uint64_t i = 0; (ret == QCOW2_OK) && (i < l2_count); i++)
            qcow2_put_be64(buf + i * 8, (l2_offset + i * cs) | OFLAG_COPIED);
        if (ret == QCOW2_OK)
            ret = qcow2_file_write(fp, l1_offset, buf, (size_t) (l1_clusters * cs));
        free(buf);
        buf = NULL;
    }
    if (ret == QCOW2_OK)
        ret = qcow2_file_write_zeroes(fp, l2_offset, l2_count * cs);

    if ((fflush(fp) != 0) && (ret == QCOW2_OK))
        ret = QCOW2_ERR_IO;
    if ((fclose(fp) != 0) && (ret == QCOW2_OK))
        ret = QCOW2_ERR_IO;

    if (ret != QCOW2_OK)
        plat_remove((char *) params->path);
    return ret;
}
