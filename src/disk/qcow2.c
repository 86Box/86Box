/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 disk image backend.
 *
 *          Reads and writes version 2 and 3 images as defined by QEMU's
 *          docs/interop/qcow2.txt: two-level cluster mapping, reference
 *          counts of any width, copy-on-write of clusters shared with
 *          internal snapshots, zero clusters, deflate and zstd compressed
 *          clusters (read), and backing files in QCOW2 or raw format.
 *          New clusters are always appended; metadata is written through
 *          in the order data, reference count, then mapping, so that an
 *          interrupted write can leak a cluster but never leave a mapped
 *          cluster without a reference.
 *
 *          The unimplemented parts of the format are described in
 *          doc/specifications/qcow2-disk-images.md.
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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#ifdef QCOW2_HAVE_ZSTD
#    include <zstd.h>
#endif
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/qcow2.h>

#define QCOW2_MAGIC              0x514649fbu
#define QCOW2_V2_HEADER_LENGTH   72u
#define QCOW2_V3_HEADER_LENGTH   104u
#define QCOW2_NEW_HEADER_LENGTH  112u
#define QCOW2_MIN_CLUSTER_BITS   9u
#define QCOW2_MAX_CLUSTER_BITS   21u
#define QCOW2_MAX_BACKING_NAME   1023u
#define QCOW2_MAX_BACKING_DEPTH  16
#define QCOW2_MAX_L1_BYTES       0x2000000ULL /* 32 MiB, as in QEMU. */
#define QCOW2_MAX_REFTABLE_BYTES 0x800000ULL  /* 8 MiB, as in QEMU. */
#define QCOW2_MAX_HOST_OFFSET    (1ULL << 56)
#define QCOW2_MAX_REFCOUNT_DEPTH 8
#define QCOW2_CACHE_SLOTS        16
#define QCOW2_NEW_REFCOUNT_ORDER 4u

/* Header field offsets. */
#define H_MAGIC              0
#define H_VERSION            4
#define H_BACKING_OFFSET     8
#define H_BACKING_SIZE       16
#define H_CLUSTER_BITS       20
#define H_SIZE               24
#define H_CRYPT_METHOD       32
#define H_L1_SIZE            36
#define H_L1_OFFSET          40
#define H_RT_OFFSET          48
#define H_RT_CLUSTERS        56
#define H_NB_SNAPSHOTS       60
#define H_SNAPSHOTS_OFFSET   64
#define H_INCOMPATIBLE       72
#define H_COMPATIBLE         80
#define H_AUTOCLEAR          88
#define H_REFCOUNT_ORDER     96
#define H_HEADER_LENGTH      100
#define H_COMPRESSION_TYPE   104

#define INCOMPAT_DIRTY       (1ULL << 0)
#define INCOMPAT_CORRUPT     (1ULL << 1)
#define INCOMPAT_DATA_FILE   (1ULL << 2)
#define INCOMPAT_COMPRESSION (1ULL << 3)
#define INCOMPAT_EXTL2       (1ULL << 4)
#define INCOMPAT_KNOWN       (INCOMPAT_DIRTY | INCOMPAT_CORRUPT | INCOMPAT_DATA_FILE | INCOMPAT_COMPRESSION | INCOMPAT_EXTL2)

#define COMPRESSION_DEFLATE  0u
#define COMPRESSION_ZSTD     1u

#define EXT_END              0x00000000u
#define EXT_BACKING_FORMAT   0xe2792acau
#define EXT_FEATURE_TABLE    0x6803f857u

#define OFLAG_COPIED         (1ULL << 63)
#define OFLAG_COMPRESSED     (1ULL << 62)
#define OFLAG_ZERO           (1ULL << 0)
#define L1E_OFFSET_MASK      0x00fffffffffffe00ULL
#define L2E_OFFSET_MASK      0x00fffffffffffe00ULL
#define L2E_STD_RESERVED     0x3f000000000001feULL
#define REFT_OFFSET_MASK     0xfffffffffffffe00ULL

enum {
    BACKING_NONE = 0,
    BACKING_RAW,
    BACKING_QCOW2
};

enum {
    CL_UNALLOCATED = 0, /* Reads from the backing file, or zeroes. */
    CL_ZERO_PLAIN,      /* Reads as zeroes, no host cluster. */
    CL_ZERO_ALLOC,      /* Reads as zeroes, host cluster kept for reuse. */
    CL_NORMAL,
    CL_COMPRESSED
};

typedef struct qcow2_cache_t {
    uint64_t offset[QCOW2_CACHE_SLOTS]; /* 0: empty, cluster 0 is never cached. */
    uint64_t used[QCOW2_CACHE_SLOTS];
    uint8_t *data[QCOW2_CACHE_SLOTS];
    uint64_t tick;
} qcow2_cache_t;

struct qcow2_t {
    FILE *fp;
    char *path;
    int   read_only;
    int   ro_reason;

    uint32_t version;
    uint32_t cluster_bits;
    uint32_t cluster_size;
    uint32_t l2_bits;
    uint64_t size;
    uint32_t header_length;
    uint64_t incompatible;
    uint64_t compatible;
    uint64_t autoclear;
    uint8_t  compression_type;
    uint32_t nb_snapshots;
    uint64_t snapshots_offset;

    uint32_t  l1_size;
    uint64_t  l1_offset;
    uint64_t *l1; /* Host byte order. */

    uint64_t  rt_offset;
    uint32_t  rt_clusters;
    uint64_t  rt_entries;
    uint64_t *rt; /* Host byte order; loaded only for writable images. */
    uint32_t  refcount_order;
    uint32_t  rb_bits; /* log2 of the entries in a refcount block. */
    uint64_t  refcount_max;

    uint64_t alloc_offset; /* Clusters are allocated at or after this offset. */
    int      rc_depth;
    int      growing_rt;

    qcow2_cache_t l2_cache;
    qcow2_cache_t rb_cache;

    uint8_t *cow_buf;    /* One cluster. */
    uint8_t *comp_buf;   /* Two clusters, the largest compressed extent. */
    uint8_t *decomp_buf; /* One cluster. */
    uint8_t *zero_buf;   /* One cluster, allocated on first use. */
    uint64_t decomp_entry;
    int      decomp_valid;
#ifdef QCOW2_HAVE_ZSTD
    ZSTD_DCtx *zstd;
#endif

    char    *backing_name;
    char    *backing_path;
    int      backing_type;
    qcow2_t *backing;
    FILE    *backing_fp;
    uint64_t backing_size;
};

#ifdef ENABLE_QCOW2_LOG
int qcow2_do_log = ENABLE_QCOW2_LOG;

static void
qcow2_log(const char *fmt, ...)
{
    va_list ap;

    if (qcow2_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define qcow2_log(fmt, ...)
#endif

static uint16_t
be16(const uint8_t *p)
{
    return (uint16_t) (((uint16_t) p[0] << 8) | p[1]);
}

static uint32_t
be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

static uint64_t
be64(const uint8_t *p)
{
    return ((uint64_t) be32(p) << 32) | be32(p + 4);
}

static void
put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t) (v >> 8);
    p[1] = (uint8_t) v;
}

static void
put_be32(uint8_t *p, uint32_t v)
{
    put_be16(p, (uint16_t) (v >> 16));
    put_be16(p + 2, (uint16_t) v);
}

static void
put_be64(uint8_t *p, uint64_t v)
{
    put_be32(p, (uint32_t) (v >> 32));
    put_be32(p + 4, (uint32_t) v);
}

static uint64_t
div_round_up(uint64_t value, uint64_t divisor)
{
    return (value / divisor) + ((value % divisor) ? 1 : 0);
}

static char *
string_dup(const char *s)
{
    const size_t len = strlen(s) + 1;
    char        *d   = (char *) malloc(len);

    if (d)
        memcpy(d, s, len);
    return d;
}

/* Host file access. */

static int
file_seek(FILE *fp, uint64_t offset)
{
    if (offset > (uint64_t) INT64_MAX)
        return -1;
    return fseeko64(fp, (int64_t) offset, SEEK_SET);
}

static int64_t
file_length(FILE *fp)
{
    if (fseeko64(fp, 0, SEEK_END) != 0)
        return -1;
    return (int64_t) ftello64(fp);
}

/* The part of the range that lies past the end of the file reads as
   zeroes, as it does from a sparse file. */
static int
file_read(FILE *fp, uint64_t offset, void *buffer, size_t length)
{
    size_t done;

    if (!length)
        return QCOW2_OK;
    if (file_seek(fp, offset) != 0)
        return QCOW2_ERR_IO;

    done = fread(buffer, 1, length, fp);
    if (done < length) {
        const int failed = ferror(fp);

        clearerr(fp);
        if (failed)
            return QCOW2_ERR_IO;
        memset((uint8_t *) buffer + done, 0, length - done);
    }

    return QCOW2_OK;
}

static int
file_write(FILE *fp, uint64_t offset, const void *buffer, size_t length)
{
    if (!length)
        return QCOW2_OK;
    if ((file_seek(fp, offset) != 0) || (fwrite(buffer, 1, length, fp) != length)) {
        clearerr(fp);
        return QCOW2_ERR_IO;
    }

    return QCOW2_OK;
}

static int
file_write_zeroes(FILE *fp, uint64_t offset, uint64_t length)
{
    static const uint8_t zeroes[4096] = { 0 };

    if (!length)
        return QCOW2_OK;
    if (file_seek(fp, offset) != 0)
        return QCOW2_ERR_IO;

    while (length) {
        const size_t n = (length > sizeof(zeroes)) ? sizeof(zeroes) : (size_t) length;

        if (fwrite(zeroes, 1, n, fp) != n) {
            clearerr(fp);
            return QCOW2_ERR_IO;
        }
        length -= n;
    }

    return QCOW2_OK;
}

static int
q_write(qcow2_t *q, uint64_t offset, const void *buffer, size_t length)
{
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    return file_write(q->fp, offset, buffer, length);
}

static int
q_flush(qcow2_t *q)
{
    return (fflush(q->fp) != 0) ? QCOW2_ERR_IO : QCOW2_OK;
}

/* Metadata cluster cache. Entries are written through: the cached copy
   never holds anything that is not already in the file. */

static void
cache_free(qcow2_cache_t *c)
{
    for (int i = 0; i < QCOW2_CACHE_SLOTS; i++) {
        free(c->data[i]);
        c->data[i]   = NULL;
        c->offset[i] = 0;
    }
}

static void
cache_drop(qcow2_cache_t *c, uint64_t offset)
{
    for (int i = 0; i < QCOW2_CACHE_SLOTS; i++) {
        if (c->offset[i] == offset)
            c->offset[i] = 0;
    }
}

static int
cache_find(const qcow2_cache_t *c, uint64_t offset)
{
    for (int i = 0; i < QCOW2_CACHE_SLOTS; i++) {
        if (c->offset[i] == offset)
            return i;
    }
    return -1;
}

static int
cache_victim(qcow2_t *q, qcow2_cache_t *c)
{
    int      victim = 0;
    uint64_t oldest = UINT64_MAX;

    for (int i = 0; i < QCOW2_CACHE_SLOTS; i++) {
        if (!c->offset[i]) {
            victim = i;
            break;
        }
        if (c->used[i] < oldest) {
            oldest = c->used[i];
            victim = i;
        }
    }

    if (!c->data[victim]) {
        c->data[victim] = (uint8_t *) malloc(q->cluster_size);
        if (!c->data[victim])
            return -1;
    }
    c->offset[victim] = 0;
    return victim;
}

static int
cache_get(qcow2_t *q, qcow2_cache_t *c, uint64_t offset, uint8_t **table)
{
    int slot = cache_find(c, offset);
    int ret;

    if (slot < 0) {
        slot = cache_victim(q, c);
        if (slot < 0)
            return QCOW2_ERR_NO_MEMORY;
        ret = file_read(q->fp, offset, c->data[slot], q->cluster_size);
        if (ret != QCOW2_OK)
            return ret;
        c->offset[slot] = offset;
    }

    c->used[slot] = ++c->tick;
    *table        = c->data[slot];
    return QCOW2_OK;
}

/* Caches a new table with the given contents, or zeroes if NULL. */
static int
cache_put(qcow2_t *q, qcow2_cache_t *c, uint64_t offset, const uint8_t *contents, uint8_t **table)
{
    int slot;

    cache_drop(c, offset);
    slot = cache_victim(q, c);
    if (slot < 0)
        return QCOW2_ERR_NO_MEMORY;

    if (contents)
        memcpy(c->data[slot], contents, q->cluster_size);
    else
        memset(c->data[slot], 0, q->cluster_size);
    c->offset[slot] = offset;
    c->used[slot]   = ++c->tick;
    if (table)
        *table = c->data[slot];
    return QCOW2_OK;
}

/* Reference counts. */

static uint64_t
rb_get(const qcow2_t *q, const uint8_t *rb, uint64_t i)
{
    switch (q->refcount_order) {
        case 0:
            return (rb[i >> 3] >> (i & 7)) & 0x1;
        case 1:
            return (rb[i >> 2] >> ((i & 3) * 2)) & 0x3;
        case 2:
            return (rb[i >> 1] >> ((i & 1) * 4)) & 0xf;
        case 3:
            return rb[i];
        case 4:
            return be16(rb + (i << 1));
        case 5:
            return be32(rb + (i << 2));
        default:
            return be64(rb + (i << 3));
    }
}

static void
rb_set(const qcow2_t *q, uint8_t *rb, uint64_t i, uint64_t value)
{
    unsigned shift;

    switch (q->refcount_order) {
        case 0:
            shift      = (unsigned) (i & 7);
            rb[i >> 3] = (uint8_t) ((rb[i >> 3] & ~(0x1u << shift)) | ((value & 0x1u) << shift));
            break;
        case 1:
            shift      = (unsigned) ((i & 3) * 2);
            rb[i >> 2] = (uint8_t) ((rb[i >> 2] & ~(0x3u << shift)) | ((value & 0x3u) << shift));
            break;
        case 2:
            shift      = (unsigned) ((i & 1) * 4);
            rb[i >> 1] = (uint8_t) ((rb[i >> 1] & ~(0xfu << shift)) | ((value & 0xfu) << shift));
            break;
        case 3:
            rb[i] = (uint8_t) value;
            break;
        case 4:
            put_be16(rb + (i << 1), (uint16_t) value);
            break;
        case 5:
            put_be32(rb + (i << 2), (uint32_t) value);
            break;
        default:
            put_be64(rb + (i << 3), value);
            break;
    }
}

/* The bytes of a refcount block that hold entry i. */
static void
rb_span(const qcow2_t *q, uint64_t i, size_t *byte, size_t *length)
{
    if (q->refcount_order <= 3) {
        *byte   = (size_t) (i >> (3 - q->refcount_order));
        *length = 1;
    } else {
        *length = (size_t) 1 << (q->refcount_order - 3);
        *byte   = (size_t) i * *length;
    }
}

static int
get_refcount(qcow2_t *q, uint64_t host, uint64_t *refcount)
{
    const uint64_t cluster = host >> q->cluster_bits;
    const uint64_t rt_idx  = cluster >> q->rb_bits;
    uint64_t       rb_off;
    uint8_t       *rb;
    int            ret;

    *refcount = 0;
    if (rt_idx >= q->rt_entries)
        return QCOW2_OK;

    rb_off = q->rt[rt_idx] & REFT_OFFSET_MASK;
    if (!rb_off)
        return QCOW2_OK;
    if (rb_off & (q->cluster_size - 1))
        return QCOW2_ERR_CORRUPT;

    ret = cache_get(q, &q->rb_cache, rb_off, &rb);
    if (ret == QCOW2_OK)
        *refcount = rb_get(q, rb, cluster & ((1ULL << q->rb_bits) - 1));
    return ret;
}

/* Finds count contiguous free clusters at or after the allocation offset.
   Their reference counts are left at zero. */
static int
reserve_clusters(qcow2_t *q, uint64_t count, uint64_t *offset)
{
    const uint64_t cs    = q->cluster_size;
    uint64_t       start = q->alloc_offset;
    uint64_t       i     = 0;
    uint64_t       refcount;
    int            ret;

    while (i < count) {
        if (start + (i + 1) * cs > QCOW2_MAX_HOST_OFFSET)
            return QCOW2_ERR_TOO_LARGE;
        ret = get_refcount(q, start + i * cs, &refcount);
        if (ret != QCOW2_OK)
            return ret;
        if (refcount) {
            start += (i + 1) * cs;
            i = 0;
        } else
            i++;
    }

    q->alloc_offset = start + count * cs;
    *offset         = start;
    return QCOW2_OK;
}

static int
write_rt_entry(qcow2_t *q, uint64_t idx)
{
    uint8_t entry[8];

    put_be64(entry, q->rt[idx]);
    return q_write(q, q->rt_offset + idx * 8, entry, sizeof(entry));
}

static int grow_refcount_table(qcow2_t *q, uint64_t min_index);

static int
update_refcount(qcow2_t *q, uint64_t host, int delta)
{
    const uint64_t cluster = host >> q->cluster_bits;
    const uint64_t rt_idx  = cluster >> q->rb_bits;
    const uint64_t mask    = (1ULL << q->rb_bits) - 1;
    uint64_t       rb_off;
    uint64_t       refcount;
    uint8_t       *rb;
    size_t         byte;
    size_t         length;
    int            ret = QCOW2_OK;

    if (++q->rc_depth > QCOW2_MAX_REFCOUNT_DEPTH) {
        ret = QCOW2_ERR_CORRUPT;
        goto out;
    }

    if (rt_idx >= q->rt_entries) {
        if (delta < 0) {
            ret = QCOW2_ERR_CORRUPT;
            goto out;
        }
        ret = grow_refcount_table(q, rt_idx);
        if (ret != QCOW2_OK)
            goto out;
    }

    rb_off = q->rt[rt_idx] & REFT_OFFSET_MASK;
    if (rb_off & (q->cluster_size - 1)) {
        ret = QCOW2_ERR_CORRUPT;
        goto out;
    }

    if (!rb_off) {
        uint64_t new_rb;
        int      self;

        if (delta < 0) {
            ret = QCOW2_ERR_CORRUPT;
            goto out;
        }

        ret = reserve_clusters(q, 1, &new_rb);
        if (ret == QCOW2_OK)
            ret = cache_put(q, &q->rb_cache, new_rb, NULL, &rb);
        if (ret != QCOW2_OK)
            goto out;

        /* A refcount block that covers itself counts itself before it is
           linked; otherwise it is counted in the block that covers it. */
        self = (((new_rb >> q->cluster_bits) >> q->rb_bits) == rt_idx);
        if (self)
            rb_set(q, rb, (new_rb >> q->cluster_bits) & mask, 1);
        ret = q_write(q, new_rb, rb, q->cluster_size);
        if (ret != QCOW2_OK) {
            cache_drop(&q->rb_cache, new_rb);
            goto out;
        }
        if (!self) {
            ret = update_refcount(q, new_rb, 1);
            if (ret != QCOW2_OK)
                goto out;
        }

        rb_off = q->rt[rt_idx] & REFT_OFFSET_MASK;
        if (!rb_off) {
            q->rt[rt_idx] = new_rb;
            ret           = write_rt_entry(q, rt_idx);
            if (ret != QCOW2_OK)
                goto out;
            rb_off = new_rb;
        }
    }

    ret = cache_get(q, &q->rb_cache, rb_off, &rb);
    if (ret != QCOW2_OK)
        goto out;

    refcount = rb_get(q, rb, cluster & mask);
    if (delta < 0) {
        if (refcount < (uint64_t) -delta) {
            ret = QCOW2_ERR_CORRUPT;
            goto out;
        }
    } else if ((q->refcount_max - refcount) < (uint64_t) delta) {
        ret = QCOW2_ERR_TOO_LARGE;
        goto out;
    }

    rb_set(q, rb, cluster & mask, refcount + (uint64_t) (int64_t) delta);
    rb_span(q, cluster & mask, &byte, &length);
    ret = q_write(q, rb_off + byte, rb + byte, length);
    if (ret != QCOW2_OK)
        cache_drop(&q->rb_cache, rb_off);

out:
    q->rc_depth--;
    return ret;
}

static int
alloc_clusters(qcow2_t *q, uint64_t count, uint64_t *offset)
{
    uint64_t start;
    int      ret = reserve_clusters(q, count, &start);

    for (uint64_t i = 0; (ret == QCOW2_OK) && (i < count); i++)
        ret = update_refcount(q, start + i * q->cluster_size, 1);

    if (ret == QCOW2_OK)
        *offset = start;
    return ret;
}

/* Moves the refcount table to a larger one at the end of the file. The
   header is switched to the new table only once the table and the
   reference counts of its own clusters are written. */
static int
grow_refcount_table(qcow2_t *q, uint64_t min_index)
{
    const uint64_t cs          = q->cluster_size;
    const uint64_t per_cluster = cs / 8;
    uint64_t       new_clusters;
    uint64_t       new_entries;
    uint64_t       new_off = 0;
    uint64_t      *new_rt;
    uint64_t      *old_rt;
    uint64_t       old_off;
    uint64_t       old_entries;
    uint32_t       old_clusters;
    uint8_t       *buf;
    uint8_t        hdr[12];
    int            ret;

    if (q->growing_rt)
        return QCOW2_ERR_CORRUPT;

    new_clusters = (uint64_t) q->rt_clusters + (q->rt_clusters >> 1) + 1;
    if (new_clusters < div_round_up(min_index + 1, per_cluster))
        new_clusters = div_round_up(min_index + 1, per_cluster);

    for (int attempt = 0;; attempt++) {
        uint64_t last;

        if ((attempt > 64) || (new_clusters * cs > QCOW2_MAX_REFTABLE_BYTES))
            return QCOW2_ERR_TOO_LARGE;

        /* The new table must also cover itself and the refcount blocks
           that its own clusters may need. */
        last = (q->alloc_offset >> q->cluster_bits) + new_clusters + (new_clusters >> q->rb_bits) + 2;
        if ((last >> q->rb_bits) >= new_clusters * per_cluster) {
            new_clusters++;
            continue;
        }

        ret = reserve_clusters(q, new_clusters, &new_off);
        if (ret != QCOW2_OK)
            return ret;

        last = (new_off >> q->cluster_bits) + new_clusters + (new_clusters >> q->rb_bits) + 2;
        if ((last >> q->rb_bits) < new_clusters * per_cluster)
            break;
        new_clusters++;
    }

    new_entries = new_clusters * per_cluster;
    new_rt      = (uint64_t *) calloc((size_t) new_entries, sizeof(uint64_t));
    buf         = (uint8_t *) calloc((size_t) new_clusters, (size_t) cs);
    if (!new_rt || !buf) {
        free(new_rt);
        free(buf);
        return QCOW2_ERR_NO_MEMORY;
    }

    memcpy(new_rt, q->rt, (size_t) q->rt_entries * sizeof(uint64_t));
    for (uint64_t i = 0; i < q->rt_entries; i++)
        put_be64(buf + i * 8, new_rt[i]);
    ret = q_write(q, new_off, buf, (size_t) (new_clusters * cs));
    free(buf);
    if (ret != QCOW2_OK) {
        free(new_rt);
        return ret;
    }

    old_rt       = q->rt;
    old_off      = q->rt_offset;
    old_entries  = q->rt_entries;
    old_clusters = q->rt_clusters;

    q->rt          = new_rt;
    q->rt_offset   = new_off;
    q->rt_entries  = new_entries;
    q->rt_clusters = (uint32_t) new_clusters;

    q->growing_rt = 1;
    for (uint64_t i = 0; (ret == QCOW2_OK) && (i < new_clusters); i++)
        ret = update_refcount(q, new_off + i * cs, 1);
    q->growing_rt = 0;

    if (ret == QCOW2_OK)
        ret = q_flush(q);
    if (ret == QCOW2_OK) {
        put_be64(hdr, new_off);
        put_be32(hdr + 8, (uint32_t) new_clusters);
        ret = q_write(q, H_RT_OFFSET, hdr, sizeof(hdr));
    }
    if (ret == QCOW2_OK)
        ret = q_flush(q);

    if (ret != QCOW2_OK) {
        /* The header still names the old table. Clusters allocated for the
           new one leak, which is harmless. */
        free(new_rt);
        q->rt          = old_rt;
        q->rt_offset   = old_off;
        q->rt_entries  = old_entries;
        q->rt_clusters = old_clusters;
        return ret;
    }

    free(old_rt);
    qcow2_log("QCOW2: refcount table moved to %016" PRIx64 ", %" PRIu64 " clusters\n", new_off, new_clusters);

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < old_clusters); i++)
        ret = update_refcount(q, old_off + (uint64_t) i * cs, -1);
    return ret;
}

/* Cluster mapping. */

static uint64_t
l2_index(const qcow2_t *q, uint64_t guest)
{
    return (guest >> q->cluster_bits) & ((1ULL << q->l2_bits) - 1);
}

static uint64_t
l1_index(const qcow2_t *q, uint64_t guest)
{
    return guest >> (q->cluster_bits + q->l2_bits);
}

static int
write_l1_entry(qcow2_t *q, uint64_t idx)
{
    uint8_t entry[8];

    put_be64(entry, q->l1[idx]);
    return q_write(q, q->l1_offset + idx * 8, entry, sizeof(entry));
}

static int
lookup_l2_entry(qcow2_t *q, uint64_t guest, uint64_t *entry)
{
    const uint64_t idx = l1_index(q, guest);
    uint64_t       l2_off;
    uint8_t       *table;
    int            ret;

    *entry = 0;
    if (idx >= q->l1_size)
        return QCOW2_OK;

    l2_off = q->l1[idx] & L1E_OFFSET_MASK;
    if (!l2_off)
        return QCOW2_OK;
    if (l2_off & (q->cluster_size - 1))
        return QCOW2_ERR_CORRUPT;

    ret = cache_get(q, &q->l2_cache, l2_off, &table);
    if (ret == QCOW2_OK)
        *entry = be64(table + l2_index(q, guest) * 8);
    return ret;
}

static int
classify(const qcow2_t *q, uint64_t entry, int *type, uint64_t *host)
{
    uint64_t offset;

    *host = 0;
    if (entry & OFLAG_COMPRESSED) {
        *type = CL_COMPRESSED;
        return QCOW2_OK;
    }

    if (entry & L2E_STD_RESERVED)
        return QCOW2_ERR_CORRUPT;
    offset = entry & L2E_OFFSET_MASK;
    if (offset & (q->cluster_size - 1))
        return QCOW2_ERR_CORRUPT;

    if (entry & OFLAG_ZERO) {
        if (q->version < 3)
            return QCOW2_ERR_CORRUPT;
        *type = offset ? CL_ZERO_ALLOC : CL_ZERO_PLAIN;
    } else
        *type = offset ? CL_NORMAL : CL_UNALLOCATED;

    *host = offset;
    return QCOW2_OK;
}

static void
compressed_extent(const qcow2_t *q, uint64_t entry, uint64_t *offset, uint64_t *sectors)
{
    const uint32_t shift = 62u - (q->cluster_bits - 8u);

    *offset  = entry & ((1ULL << shift) - 1);
    *sectors = ((entry >> shift) & ((1ULL << (q->cluster_bits - 8u)) - 1)) + 1;
}

static int
inflate_cluster(qcow2_t *q, size_t length)
{
    z_stream strm;
    int      zret;
    int      ok;

    memset(&strm, 0, sizeof(strm));
    if (inflateInit2(&strm, -15) != Z_OK)
        return QCOW2_ERR_NO_MEMORY;

    strm.next_in   = q->comp_buf;
    strm.avail_in  = (uInt) length;
    strm.next_out  = q->decomp_buf;
    strm.avail_out = q->cluster_size;

    /* Compressed data ends somewhere in its last sector; whatever follows
       is padding. The output must fill exactly one cluster. */
    zret = inflate(&strm, Z_FINISH);
    ok   = ((zret == Z_STREAM_END) || (zret == Z_BUF_ERROR)) && (strm.avail_out == 0);
    inflateEnd(&strm);

    return ok ? QCOW2_OK : QCOW2_ERR_CORRUPT;
}

static int
zstd_cluster(qcow2_t *q, size_t length)
{
#ifdef QCOW2_HAVE_ZSTD
    ZSTD_inBuffer  in   = { q->comp_buf, length, 0 };
    ZSTD_outBuffer out  = { q->decomp_buf, q->cluster_size, 0 };
    size_t         zret = 0;

    if (!q->zstd) {
        q->zstd = ZSTD_createDCtx();
        if (!q->zstd)
            return QCOW2_ERR_NO_MEMORY;
    } else
        ZSTD_DCtx_reset(q->zstd, ZSTD_reset_session_only);

    while (out.pos < out.size) {
        const size_t in_pos  = in.pos;
        const size_t out_pos = out.pos;

        zret = ZSTD_decompressStream(q->zstd, &out, &in);
        if (ZSTD_isError(zret))
            return QCOW2_ERR_CORRUPT;
        if ((in.pos <= in_pos) && (out.pos <= out_pos))
            return QCOW2_ERR_CORRUPT;
    }

    /* A frame that is not fully flushed decodes to more than a cluster. */
    return zret ? QCOW2_ERR_CORRUPT : QCOW2_OK;
#else
    (void) q;
    (void) length;
    return QCOW2_ERR_UNSUPPORTED;
#endif
}

static int
decompress_cluster(qcow2_t *q, uint64_t entry)
{
    uint64_t offset;
    uint64_t sectors;
    size_t   length;
    int      ret;

    if (q->decomp_valid && (q->decomp_entry == entry))
        return QCOW2_OK;
    q->decomp_valid = 0;

    compressed_extent(q, entry, &offset, &sectors);
    length = (size_t) (sectors * 512u - (offset & 511u));
    if ((offset < q->cluster_size) || (offset + length > QCOW2_MAX_HOST_OFFSET))
        return QCOW2_ERR_CORRUPT;

    ret = file_read(q->fp, offset, q->comp_buf, length);
    if (ret != QCOW2_OK)
        return ret;

    ret = (q->compression_type == COMPRESSION_ZSTD) ? zstd_cluster(q, length) : inflate_cluster(q, length);
    if (ret == QCOW2_OK) {
        q->decomp_entry = entry;
        q->decomp_valid = 1;
    }
    return ret;
}

/* Releases the host clusters that a compressed cluster occupies. */
static int
free_compressed(qcow2_t *q, uint64_t entry)
{
    uint64_t offset;
    uint64_t sectors;
    uint64_t end;
    int      ret = QCOW2_OK;

    compressed_extent(q, entry, &offset, &sectors);
    offset &= ~511ULL;
    end             = offset + sectors * 512u;
    q->decomp_valid = 0;

    for (uint64_t c = offset & ~((uint64_t) q->cluster_size - 1); (ret == QCOW2_OK) && (c < end); c += q->cluster_size)
        ret = update_refcount(q, c, -1);
    return ret;
}

static uint64_t
backing_size(const qcow2_t *q)
{
    switch (q->backing_type) {
        case BACKING_QCOW2:
            return q->backing->size;
        case BACKING_RAW:
            return q->backing_size;
        default:
            return 0;
    }
}

static int
read_backing(qcow2_t *q, uint64_t guest, uint8_t *buffer, size_t length)
{
    const uint64_t size  = backing_size(q);
    size_t         avail = 0;
    int            ret   = QCOW2_OK;

    if (guest < size)
        avail = ((size - guest) < length) ? (size_t) (size - guest) : length;

    if (avail) {
        if (q->backing_type == BACKING_QCOW2)
            ret = qcow2_read(q->backing, guest, buffer, avail);
        else
            ret = file_read(q->backing_fp, guest, buffer, avail);
    }
    if (ret == QCOW2_OK)
        memset(buffer + avail, 0, length - avail);
    return ret;
}

static int
set_l2_entry(qcow2_t *q, uint64_t l2_off, uint64_t idx, uint64_t value)
{
    uint8_t *table;
    int      ret = cache_get(q, &q->l2_cache, l2_off, &table);

    if (ret != QCOW2_OK)
        return ret;

    put_be64(table + idx * 8, value);
    ret = q_write(q, l2_off + idx * 8, table + idx * 8, 8);
    if (ret != QCOW2_OK)
        cache_drop(&q->l2_cache, l2_off);
    return ret;
}

/* Makes the L2 table that maps guest writable: allocates it, or copies it
   if an internal snapshot shares it. */
static int
prepare_l2(qcow2_t *q, uint64_t guest, uint64_t *l2_off)
{
    const uint64_t idx = l1_index(q, guest);
    uint64_t       old;
    uint64_t       refcount;
    uint64_t       new_off;
    uint8_t       *table;
    int            ret;

    if (idx >= q->l1_size)
        return QCOW2_ERR_CORRUPT;

    old = q->l1[idx] & L1E_OFFSET_MASK;
    if (old & (q->cluster_size - 1))
        return QCOW2_ERR_CORRUPT;

    if (old) {
        if (q->l1[idx] & OFLAG_COPIED) {
            *l2_off = old;
            return QCOW2_OK;
        }

        ret = get_refcount(q, old, &refcount);
        if (ret != QCOW2_OK)
            return ret;
        if (!refcount)
            return QCOW2_ERR_CORRUPT;
        if (refcount == 1) {
            q->l1[idx] = old | OFLAG_COPIED;
            *l2_off    = old;
            return write_l1_entry(q, idx);
        }

        ret = cache_get(q, &q->l2_cache, old, &table);
        if (ret != QCOW2_OK)
            return ret;
        memcpy(q->cow_buf, table, q->cluster_size);
    } else
        memset(q->cow_buf, 0, q->cluster_size);

    ret = alloc_clusters(q, 1, &new_off);
    if (ret == QCOW2_OK)
        ret = q_write(q, new_off, q->cow_buf, q->cluster_size);
    if (ret == QCOW2_OK)
        ret = cache_put(q, &q->l2_cache, new_off, q->cow_buf, NULL);
    if (ret != QCOW2_OK)
        return ret;

    q->l1[idx] = new_off | OFLAG_COPIED;
    ret        = write_l1_entry(q, idx);
    if (ret != QCOW2_OK)
        return ret;

    if (old) {
        cache_drop(&q->l2_cache, old);
        ret = update_refcount(q, old, -1);
    }

    *l2_off = new_off;
    return ret;
}

static int
write_cluster(qcow2_t *q, uint64_t guest, const uint8_t *data, size_t length)
{
    const uint64_t cs       = q->cluster_size;
    const uint64_t in       = guest & (cs - 1);
    const uint64_t idx      = l2_index(q, guest);
    const uint8_t *src      = data;
    int            in_place = 0;
    uint64_t       l2_off;
    uint64_t       entry;
    uint64_t       host;
    uint64_t       refcount;
    uint64_t       new_host;
    uint8_t       *table;
    int            type;
    int            ret;

    ret = prepare_l2(q, guest, &l2_off);
    if (ret == QCOW2_OK)
        ret = cache_get(q, &q->l2_cache, l2_off, &table);
    if (ret != QCOW2_OK)
        return ret;

    entry = be64(table + idx * 8);
    ret   = classify(q, entry, &type, &host);
    if (ret != QCOW2_OK)
        return ret;

    if ((type == CL_NORMAL) || (type == CL_ZERO_ALLOC)) {
        if (entry & OFLAG_COPIED)
            in_place = 1;
        else {
            ret = get_refcount(q, host, &refcount);
            if (ret != QCOW2_OK)
                return ret;
            if (!refcount)
                return QCOW2_ERR_CORRUPT;
            in_place = (refcount == 1);
        }
    }

    if (in_place && (type == CL_NORMAL)) {
        ret = q_write(q, host + in, data, length);
        if ((ret == QCOW2_OK) && !(entry & OFLAG_COPIED))
            ret = set_l2_entry(q, l2_off, idx, host | OFLAG_COPIED);
        return ret;
    }

    /* The whole cluster is written: fill in the part outside the request. */
    if (length < cs) {
        switch (type) {
            case CL_UNALLOCATED:
                ret = read_backing(q, guest - in, q->cow_buf, (size_t) cs);
                break;
            case CL_NORMAL:
                ret = file_read(q->fp, host, q->cow_buf, (size_t) cs);
                break;
            case CL_COMPRESSED:
                ret = decompress_cluster(q, entry);
                if (ret == QCOW2_OK)
                    memcpy(q->cow_buf, q->decomp_buf, (size_t) cs);
                break;
            default:
                memset(q->cow_buf, 0, (size_t) cs);
                break;
        }
        if (ret != QCOW2_OK)
            return ret;
        memcpy(q->cow_buf + in, data, length);
        src = q->cow_buf;
    }

    if (in_place) {
        /* An allocated zero cluster keeps its host cluster. */
        ret = q_write(q, host, src, (size_t) cs);
        if (ret == QCOW2_OK)
            ret = set_l2_entry(q, l2_off, idx, host | OFLAG_COPIED);
        return ret;
    }

    ret = alloc_clusters(q, 1, &new_host);
    if (ret == QCOW2_OK)
        ret = q_write(q, new_host, src, (size_t) cs);
    if (ret == QCOW2_OK)
        ret = set_l2_entry(q, l2_off, idx, new_host | OFLAG_COPIED);
    if (ret != QCOW2_OK)
        return ret;

    if (type == CL_COMPRESSED)
        return free_compressed(q, entry);
    if ((type == CL_NORMAL) || (type == CL_ZERO_ALLOC))
        return update_refcount(q, host, -1);
    return QCOW2_OK;
}

static int
check_range(const qcow2_t *q, uint64_t offset, uint64_t length)
{
    return ((offset <= q->size) && (length <= q->size - offset)) ? QCOW2_OK : QCOW2_ERR_RANGE;
}

int
qcow2_read(qcow2_t *q, uint64_t offset, void *buffer, size_t length)
{
    const uint64_t cs = q ? q->cluster_size : 0;
    uint8_t       *p  = (uint8_t *) buffer;
    int            ret;

    if (!q || (!buffer && length))
        return QCOW2_ERR_INVALID_PARAM;
    ret = check_range(q, offset, length);

    while ((ret == QCOW2_OK) && length) {
        const uint64_t in    = offset & (cs - 1);
        size_t         chunk = ((cs - in) < length) ? (size_t) (cs - in) : length;
        uint64_t       entry;
        uint64_t       host;
        int            type;

        ret = lookup_l2_entry(q, offset, &entry);
        if (ret == QCOW2_OK)
            ret = classify(q, entry, &type, &host);
        if (ret != QCOW2_OK)
            break;

        switch (type) {
            case CL_UNALLOCATED:
                ret = read_backing(q, offset, p, chunk);
                break;
            case CL_ZERO_PLAIN:
            case CL_ZERO_ALLOC:
                memset(p, 0, chunk);
                break;
            case CL_NORMAL:
                /* Read runs of contiguous host clusters at once. */
                while (chunk < length) {
                    const size_t next = ((length - chunk) < cs) ? (length - chunk) : (size_t) cs;
                    uint64_t     next_entry;
                    uint64_t     next_host;
                    int          next_type;

                    if ((lookup_l2_entry(q, offset + chunk, &next_entry) != QCOW2_OK) || (classify(q, next_entry, &next_type, &next_host) != QCOW2_OK) || (next_type != CL_NORMAL) || (next_host != host + in + chunk))
                        break;
                    chunk += next;
                }
                ret = file_read(q->fp, host + in, p, chunk);
                break;
            default:
                ret = decompress_cluster(q, entry);
                if (ret == QCOW2_OK)
                    memcpy(p, q->decomp_buf + in, chunk);
                break;
        }

        p += chunk;
        offset += chunk;
        length -= chunk;
    }

    return ret;
}

int
qcow2_write(qcow2_t *q, uint64_t offset, const void *buffer, size_t length)
{
    const uint8_t *p = (const uint8_t *) buffer;
    int            ret;

    if (!q || (!buffer && length))
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    ret = check_range(q, offset, length);

    while ((ret == QCOW2_OK) && length) {
        const uint64_t in    = offset & ((uint64_t) q->cluster_size - 1);
        const size_t   chunk = ((q->cluster_size - in) < length) ? (size_t) (q->cluster_size - in) : length;

        ret = write_cluster(q, offset, p, chunk);
        p += chunk;
        offset += chunk;
        length -= chunk;
    }

    return ret;
}

int
qcow2_write_zeroes(qcow2_t *q, uint64_t offset, uint64_t length)
{
    const uint64_t l2_span = q ? (1ULL << (q->cluster_bits + q->l2_bits)) : 0;
    int            ret;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    ret = check_range(q, offset, length);

    while ((ret == QCOW2_OK) && length) {
        const uint64_t cs    = q->cluster_size;
        const uint64_t in    = offset & (cs - 1);
        uint64_t       chunk = ((cs - in) < length) ? (cs - in) : length;
        const uint64_t idx   = l1_index(q, offset);
        uint64_t       entry;
        uint64_t       host;
        uint64_t       refcount;
        uint64_t       l2_off;
        int            type;

        /* Without a backing file, a missing L2 table already reads as zeroes. */
        if ((q->backing_type == BACKING_NONE) && (idx < q->l1_size) && !(q->l1[idx] & L1E_OFFSET_MASK)) {
            const uint64_t span = l2_span - (offset & (l2_span - 1));

            chunk = (span < length) ? span : length;
            goto next;
        }

        ret = lookup_l2_entry(q, offset, &entry);
        if (ret == QCOW2_OK)
            ret = classify(q, entry, &type, &host);
        if (ret != QCOW2_OK)
            break;

        if ((type == CL_ZERO_PLAIN) || (type == CL_ZERO_ALLOC) || ((type == CL_UNALLOCATED) && (offset >= backing_size(q))))
            goto next;

        if ((q->version >= 3) && (chunk == cs)) {
            ret = prepare_l2(q, offset, &l2_off);
            if (ret != QCOW2_OK)
                break;

            switch (type) {
                case CL_NORMAL:
                    refcount = 1;
                    if (!(entry & OFLAG_COPIED))
                        ret = get_refcount(q, host, &refcount);
                    if (ret != QCOW2_OK)
                        break;
                    if (refcount == 1)
                        ret = set_l2_entry(q, l2_off, l2_index(q, offset), host | OFLAG_ZERO | OFLAG_COPIED);
                    else {
                        ret = set_l2_entry(q, l2_off, l2_index(q, offset), OFLAG_ZERO);
                        if (ret == QCOW2_OK)
                            ret = update_refcount(q, host, -1);
                    }
                    break;
                case CL_COMPRESSED:
                    ret = set_l2_entry(q, l2_off, l2_index(q, offset), OFLAG_ZERO);
                    if (ret == QCOW2_OK)
                        ret = free_compressed(q, entry);
                    break;
                default:
                    ret = set_l2_entry(q, l2_off, l2_index(q, offset), OFLAG_ZERO);
                    break;
            }
        } else {
            if (!q->zero_buf) {
                q->zero_buf = (uint8_t *) calloc(1, q->cluster_size);
                if (!q->zero_buf) {
                    ret = QCOW2_ERR_NO_MEMORY;
                    break;
                }
            }
            ret = write_cluster(q, offset, q->zero_buf, (size_t) chunk);
        }

next:
        offset += chunk;
        length -= chunk;
    }

    return ret;
}

int
qcow2_flush(qcow2_t *q)
{
    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    return q_flush(q);
}

int
qcow2_grow(qcow2_t *q, uint64_t new_size)
{
    uint64_t  l2_cover;
    uint64_t  need_l1;
    uint64_t  old_clusters;
    uint64_t  new_l1_offset;
    uint64_t  old_l1_offset;
    uint64_t *new_l1    = NULL;
    int       relocated = 0;
    uint8_t   hdr[24];
    int       ret = QCOW2_OK;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (new_size == q->size)
        return QCOW2_OK;
    if ((new_size < q->size) || (new_size & 511u))
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (q->nb_snapshots)
        return QCOW2_ERR_UNSUPPORTED;

    l2_cover = 1ULL << (q->cluster_bits + q->l2_bits);
    need_l1  = div_round_up(new_size, l2_cover);
    if (need_l1 * 8 > QCOW2_MAX_L1_BYTES)
        return QCOW2_ERR_TOO_LARGE;

    old_clusters  = div_round_up((uint64_t) q->l1_size * 8, q->cluster_size);
    old_l1_offset = q->l1_offset;
    new_l1_offset = q->l1_offset;

    if (need_l1 > q->l1_size) {
        new_l1 = (uint64_t *) calloc((size_t) need_l1, sizeof(uint64_t));
        if (!new_l1)
            return QCOW2_ERR_NO_MEMORY;
        memcpy(new_l1, q->l1, (size_t) q->l1_size * sizeof(uint64_t));

        if (q->l1_offset && (need_l1 <= old_clusters * (q->cluster_size / 8))) {
            /* The table's last cluster has room: clear the new entries. */
            ret = file_write_zeroes(q->fp, q->l1_offset + (uint64_t) q->l1_size * 8, (need_l1 - q->l1_size) * 8);
        } else {
            const uint64_t new_clusters = div_round_up(need_l1 * 8, q->cluster_size);
            uint8_t       *buf          = (uint8_t *) calloc((size_t) new_clusters, q->cluster_size);

            if (!buf)
                ret = QCOW2_ERR_NO_MEMORY;
            if (ret == QCOW2_OK)
                ret = alloc_clusters(q, new_clusters, &new_l1_offset);
            if (ret == QCOW2_OK) {
                for (uint64_t i = 0; i < need_l1; i++)
                    put_be64(buf + i * 8, new_l1[i]);
                ret = q_write(q, new_l1_offset, buf, (size_t) (new_clusters * q->cluster_size));
            }
            free(buf);
            relocated = 1;
        }
        if (ret == QCOW2_OK)
            ret = q_flush(q);
        if (ret != QCOW2_OK) {
            free(new_l1);
            return ret;
        }
    }

    put_be64(hdr, new_size);
    put_be32(hdr + (H_CRYPT_METHOD - H_SIZE), 0);
    put_be32(hdr + (H_L1_SIZE - H_SIZE), (uint32_t) ((need_l1 > q->l1_size) ? need_l1 : q->l1_size));
    put_be64(hdr + (H_L1_OFFSET - H_SIZE), new_l1_offset);
    ret = q_write(q, H_SIZE, hdr, sizeof(hdr));
    if (ret == QCOW2_OK)
        ret = q_flush(q);
    if (ret != QCOW2_OK) {
        free(new_l1);
        return ret;
    }

    if (new_l1) {
        free(q->l1);
        q->l1        = new_l1;
        q->l1_size   = (uint32_t) need_l1;
        q->l1_offset = new_l1_offset;
    }
    q->size = new_size;

    if (relocated && old_l1_offset) {
        for (uint64_t i = 0; (ret == QCOW2_OK) && (i < old_clusters); i++)
            ret = update_refcount(q, old_l1_offset + i * q->cluster_size, -1);
    }

    return ret;
}

/* Opening. */

static int
is_absolute_path(const char *p)
{
    return (p[0] == '/') || (p[0] == '\\') || (isalpha((unsigned char) p[0]) && (p[1] == ':'));
}

/* Resolves name against the directory that holds base. */
static char *
resolve_relative(const char *base, const char *name)
{
    const char *slash = NULL;
    size_t      dir_len;
    char       *path;

    if (is_absolute_path(name))
        return string_dup(name);

    for (const char *p = base; *p; p++) {
        if ((*p == '/') || (*p == '\\'))
            slash = p;
    }
    if (!slash)
        return string_dup(name);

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
static const char *
backing_file_name(const char *name)
{
    if (!strncmp(name, "file:", 5))
        return name + 5;
    if (!strncmp(name, "json:", 5) || strstr(name, "://"))
        return NULL;
    return name;
}

static void     qcow2_free(qcow2_t *q);
static qcow2_t *open_internal(const char *path, int read_only, int depth, int *error);

static int
open_backing(qcow2_t *q, const char *name, const char *format, int depth)
{
    const char *file = backing_file_name(name);
    int         type;
    int         error = QCOW2_OK;
    int64_t     size;

    q->backing_name = string_dup(name);
    if (!q->backing_name)
        return QCOW2_ERR_NO_MEMORY;
    if (!file) {
        pclog("QCOW2: %s: backing file '%s' is not a local file\n", q->path, name);
        return QCOW2_ERR_UNSUPPORTED;
    }

    q->backing_path = resolve_relative(q->path, file);
    if (!q->backing_path)
        return QCOW2_ERR_NO_MEMORY;

    if (depth + 1 > QCOW2_MAX_BACKING_DEPTH) {
        pclog("QCOW2: %s: backing chain is longer than %d images\n", q->path, QCOW2_MAX_BACKING_DEPTH);
        return QCOW2_ERR_BACKING;
    }

    if (format[0]) {
        if (!strcmp(format, "qcow2"))
            type = BACKING_QCOW2;
        else if (!strcmp(format, "raw"))
            type = BACKING_RAW;
        else {
            pclog("QCOW2: %s: backing file format '%s' is not supported\n", q->path, format);
            return QCOW2_ERR_UNSUPPORTED;
        }
    } else
        type = qcow2_file_is_qcow2(q->backing_path) ? BACKING_QCOW2 : BACKING_RAW;

    if (type == BACKING_QCOW2) {
        q->backing = open_internal(q->backing_path, 1, depth + 1, &error);
        if (!q->backing) {
            pclog("QCOW2: %s: cannot open backing file '%s': %s\n", q->path, q->backing_path, qcow2_strerror(error));
            return (error == QCOW2_ERR_NO_MEMORY) ? error : QCOW2_ERR_BACKING;
        }
    } else {
        q->backing_fp = plat_fopen(q->backing_path, "rb");
        if (!q->backing_fp) {
            pclog("QCOW2: %s: cannot open backing file '%s'\n", q->path, q->backing_path);
            return QCOW2_ERR_BACKING;
        }
        size = file_length(q->backing_fp);
        if (size < 0)
            return QCOW2_ERR_BACKING;
        q->backing_size = (uint64_t) size;
    }

    q->backing_type = type;
    return QCOW2_OK;
}

static int
parse_header_extensions(qcow2_t *q, const uint8_t *c0, uint64_t start, uint64_t end, char *format, size_t format_size)
{
    uint64_t offset = start;

    while (offset + 8 <= end) {
        const uint32_t type   = be32(c0 + offset);
        const uint32_t length = be32(c0 + offset + 4);

        offset += 8;
        if (type == EXT_END)
            break;
        if (length > end - offset) {
            pclog("QCOW2: %s: header extension %08x is too large\n", q->path, type);
            return QCOW2_ERR_CORRUPT;
        }

        if (type == EXT_BACKING_FORMAT) {
            if (length >= format_size)
                return QCOW2_ERR_UNSUPPORTED;
            memcpy(format, c0 + offset, length);
            format[length] = '\0';
        }
        /* Other extensions describe features this backend refuses up front
           (encryption, external data files) or does not need (feature
           names, bitmaps, whose autoclear bit is cleared on writable
           opens). Unknown extensions are ignored, as specified. */

        offset += ((uint64_t) length + 7) & ~7ULL;
    }

    return QCOW2_OK;
}

static int
load_table(qcow2_t *q, uint64_t offset, uint64_t entries, uint64_t **table)
{
    const size_t bytes = (size_t) (entries ? entries : 1) * sizeof(uint64_t);
    uint8_t     *raw   = (uint8_t *) malloc(bytes);
    uint64_t    *t     = (uint64_t *) malloc(bytes);
    int          ret;

    if (!raw || !t) {
        free(raw);
        free(t);
        return QCOW2_ERR_NO_MEMORY;
    }

    ret = file_read(q->fp, offset, raw, (size_t) entries * 8);
    for (uint64_t i = 0; i < entries; i++)
        t[i] = be64(raw + i * 8);
    free(raw);

    if (ret != QCOW2_OK) {
        free(t);
        return ret;
    }
    *table = t;
    return QCOW2_OK;
}

static qcow2_t *
open_internal(const char *path, int read_only, int depth, int *error)
{
    uint8_t  hdr[QCOW2_NEW_HEADER_LENGTH] = { 0 };
    uint8_t *c0                           = NULL;
    char     format[32]                   = "";
    uint64_t backing_offset;
    uint32_t backing_length;
    uint64_t l2_cover;
    uint64_t required_l1;
    int64_t  length;
    qcow2_t *q;
    int      ret = QCOW2_OK;

    q = (qcow2_t *) calloc(1, sizeof(qcow2_t));
    if (!q) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }

    q->path      = string_dup(path);
    q->read_only = read_only;
    q->ro_reason = read_only ? QCOW2_RO_REQUESTED : 0;
    if (!q->path) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }

    q->fp = plat_fopen(path, read_only ? "rb" : "rb+");
    if (!q->fp) {
        ret = QCOW2_ERR_OPEN;
        goto fail;
    }

    length = file_length(q->fp);
    if (length < 0) {
        ret = QCOW2_ERR_IO;
        goto fail;
    }
    if (length < (int64_t) QCOW2_V2_HEADER_LENGTH) {
        ret = QCOW2_ERR_NOT_QCOW2;
        goto fail;
    }

    ret = file_read(q->fp, 0, hdr, sizeof(hdr));
    if (ret != QCOW2_OK)
        goto fail;
    if (be32(hdr + H_MAGIC) != QCOW2_MAGIC) {
        ret = QCOW2_ERR_NOT_QCOW2;
        goto fail;
    }

    q->version = be32(hdr + H_VERSION);
    if ((q->version != 2) && (q->version != 3)) {
        pclog("QCOW2: %s: version %u is not supported\n", path, q->version);
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }

    backing_offset      = be64(hdr + H_BACKING_OFFSET);
    backing_length      = be32(hdr + H_BACKING_SIZE);
    q->cluster_bits     = be32(hdr + H_CLUSTER_BITS);
    q->size             = be64(hdr + H_SIZE);
    q->l1_size          = be32(hdr + H_L1_SIZE);
    q->l1_offset        = be64(hdr + H_L1_OFFSET);
    q->rt_offset        = be64(hdr + H_RT_OFFSET);
    q->rt_clusters      = be32(hdr + H_RT_CLUSTERS);
    q->nb_snapshots     = be32(hdr + H_NB_SNAPSHOTS);
    q->snapshots_offset = be64(hdr + H_SNAPSHOTS_OFFSET);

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
    q->l2_bits      = q->cluster_bits - 3;

    if (be32(hdr + H_CRYPT_METHOD)) {
        pclog("QCOW2: %s: encrypted images are not supported\n", path);
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }

    if (q->version == 2) {
        q->header_length  = QCOW2_V2_HEADER_LENGTH;
        q->refcount_order = 4;
    } else {
        q->incompatible   = be64(hdr + H_INCOMPATIBLE);
        q->compatible     = be64(hdr + H_COMPATIBLE);
        q->autoclear      = be64(hdr + H_AUTOCLEAR);
        q->refcount_order = be32(hdr + H_REFCOUNT_ORDER);
        q->header_length  = be32(hdr + H_HEADER_LENGTH);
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
    if (q->incompatible & INCOMPAT_DATA_FILE) {
        pclog("QCOW2: %s: external data files are not supported\n", path);
        ret = QCOW2_ERR_UNSUPPORTED;
        goto fail;
    }
    if (q->incompatible & INCOMPAT_EXTL2) {
        pclog("QCOW2: %s: extended L2 entries (subclusters) are not supported\n", path);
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

    if (!q->read_only && (q->incompatible & INCOMPAT_CORRUPT)) {
        pclog("QCOW2: %s: image is marked corrupt, opening it read-only\n", path);
        q->read_only = 1;
        q->ro_reason |= QCOW2_RO_CORRUPT;
    }
    if (!q->read_only && (q->incompatible & INCOMPAT_DIRTY)) {
        pclog("QCOW2: %s: image has stale reference counts, opening it read-only\n", path);
        q->read_only = 1;
        q->ro_reason |= QCOW2_RO_DIRTY;
    }

    l2_cover    = 1ULL << (q->cluster_bits + q->l2_bits);
    required_l1 = div_round_up(q->size, l2_cover);
    if ((uint64_t) q->l1_size * 8 > QCOW2_MAX_L1_BYTES) {
        ret = QCOW2_ERR_TOO_LARGE;
        goto fail;
    }
    if ((q->l1_size < required_l1) || (q->l1_offset & (q->cluster_size - 1)) || (q->l1_offset > QCOW2_MAX_HOST_OFFSET) || (q->rt_offset > QCOW2_MAX_HOST_OFFSET) || (q->l1_offset + (uint64_t) q->l1_size * 8 > QCOW2_MAX_HOST_OFFSET) || !q->rt_clusters || !q->rt_offset || (q->rt_offset & (q->cluster_size - 1)) || (q->nb_snapshots && (q->snapshots_offset & (q->cluster_size - 1)))) {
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
    ret = file_read(q->fp, 0, c0, q->cluster_size);
    if (ret != QCOW2_OK)
        goto fail;

    if (backing_offset > q->cluster_size) {
        ret = QCOW2_ERR_CORRUPT;
        goto fail;
    }
    ret = parse_header_extensions(q, c0, q->header_length, backing_offset ? backing_offset : q->cluster_size,
                                  format, sizeof(format));
    if (ret != QCOW2_OK)
        goto fail;

    if (backing_offset && backing_length) {
        char name[QCOW2_MAX_BACKING_NAME + 1];

        if ((backing_length > QCOW2_MAX_BACKING_NAME) || (backing_offset + backing_length > q->cluster_size)) {
            ret = QCOW2_ERR_CORRUPT;
            goto fail;
        }
        memcpy(name, c0 + backing_offset, backing_length);
        name[backing_length] = '\0';
        ret                  = open_backing(q, name, format, depth);
        if (ret != QCOW2_OK)
            goto fail;
    }

    ret = load_table(q, q->l1_offset, q->l1_size, &q->l1);
    if ((ret == QCOW2_OK) && !q->read_only) {
        q->rt_entries = (uint64_t) q->rt_clusters * (q->cluster_size / 8);
        ret           = load_table(q, q->rt_offset, q->rt_entries, &q->rt);
    }
    if (ret != QCOW2_OK)
        goto fail;

    q->cow_buf    = (uint8_t *) malloc(q->cluster_size);
    q->comp_buf   = (uint8_t *) malloc((size_t) q->cluster_size * 2);
    q->decomp_buf = (uint8_t *) malloc(q->cluster_size);
    if (!q->cow_buf || !q->comp_buf || !q->decomp_buf) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }

    q->alloc_offset = ((uint64_t) length + q->cluster_size - 1) & ~((uint64_t) q->cluster_size - 1);
    if (q->alloc_offset < q->cluster_size)
        q->alloc_offset = q->cluster_size;

    /* Autoclear features describe data this backend does not maintain
       (bitmaps). Clearing the bits tells other readers so. */
    if (!q->read_only && q->autoclear) {
        uint8_t field[8] = { 0 };

        q->autoclear = 0;
        ret          = q_write(q, H_AUTOCLEAR, field, sizeof(field));
        if (ret == QCOW2_OK)
            ret = q_flush(q);
        if (ret != QCOW2_OK)
            goto fail;
    }

    qcow2_log("QCOW2: %s: v%u, %" PRIu64 " bytes, %u-byte clusters, %u-bit refcounts, %u snapshots%s%s\n",
              path, q->version, q->size, q->cluster_size, 1u << q->refcount_order, q->nb_snapshots,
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
qcow2_open(const char *path, int read_only, int *error)
{
    if (!path || !*path) {
        if (error)
            *error = QCOW2_ERR_INVALID_PARAM;
        return NULL;
    }
    return open_internal(path, read_only, 0, error);
}

static void
qcow2_free(qcow2_t *q)
{
    if (!q)
        return;

    cache_free(&q->l2_cache);
    cache_free(&q->rb_cache);
    free(q->l1);
    free(q->rt);
    free(q->cow_buf);
    free(q->comp_buf);
    free(q->decomp_buf);
    free(q->zero_buf);
#ifdef QCOW2_HAVE_ZSTD
    if (q->zstd)
        ZSTD_freeDCtx(q->zstd);
#endif
    if (q->backing)
        qcow2_free(q->backing);
    if (q->backing_fp)
        fclose(q->backing_fp);
    free(q->backing_name);
    free(q->backing_path);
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
    if (q->fp)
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
        ok = (be32(magic) == QCOW2_MAGIC);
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

uint64_t
qcow2_get_size(const qcow2_t *q)
{
    return q ? q->size : 0;
}

uint32_t
qcow2_get_cluster_size(const qcow2_t *q)
{
    return q ? q->cluster_size : 0;
}

int
qcow2_get_version(const qcow2_t *q)
{
    return q ? (int) q->version : 0;
}

uint32_t
qcow2_get_snapshot_count(const qcow2_t *q)
{
    return q ? q->nb_snapshots : 0;
}

int
qcow2_get_read_only_reason(const qcow2_t *q)
{
    return q ? q->ro_reason : 0;
}

const char *
qcow2_get_backing_name(const qcow2_t *q)
{
    return q ? q->backing_name : NULL;
}

const char *
qcow2_get_backing_path(const qcow2_t *q)
{
    return q ? q->backing_path : NULL;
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

/* Opens a prospective backing file to find its format and size. */
static int
probe_backing(const char *image_path, const char *name, char *format, size_t format_size, uint64_t *size)
{
    const char *file = backing_file_name(name);
    char       *path;
    int         ret = QCOW2_OK;

    if (!file)
        return QCOW2_ERR_UNSUPPORTED;
    path = resolve_relative(image_path, file);
    if (!path)
        return QCOW2_ERR_NO_MEMORY;

    if (qcow2_file_is_qcow2(path)) {
        int      error;
        qcow2_t *b = open_internal(path, 1, 1, &error);

        if (b) {
            *size = b->size;
            snprintf(format, format_size, "qcow2");
            qcow2_free(b);
        } else
            ret = (error == QCOW2_ERR_NO_MEMORY) ? error : QCOW2_ERR_BACKING;
    } else {
        FILE   *fp = plat_fopen(path, "rb");
        int64_t length;

        if (!fp)
            ret = QCOW2_ERR_BACKING;
        else {
            length = file_length(fp);
            fclose(fp);
            if (length < 0)
                ret = QCOW2_ERR_BACKING;
            else {
                *size = (uint64_t) length;
                snprintf(format, format_size, "raw");
            }
        }
    }

    free(path);
    return ret;
}

int
qcow2_create(const qcow2_create_params_t *params)
{
    uint64_t cs;
    uint32_t cluster_bits = 0;
    uint64_t size;
    uint64_t l1_size;
    uint64_t l1_clusters;
    uint64_t rb_entries;
    uint64_t rt_clusters = 1;
    uint64_t rb_count    = 0;
    uint64_t total;
    uint64_t rt_offset;
    uint64_t rb_offset;
    uint64_t l1_offset;
    uint64_t ext;
    size_t   name_len  = 0;
    char     format[8] = "";
    uint8_t *buf       = NULL;
    FILE    *fp        = NULL;
    int      ret       = QCOW2_OK;

    if (!params || !params->path || !*params->path)
        return QCOW2_ERR_INVALID_PARAM;

    cs = params->cluster_size ? params->cluster_size : QCOW2_DEFAULT_CLUSTER_SIZE;
    if ((cs < QCOW2_MIN_CLUSTER_SIZE) || (cs > QCOW2_MAX_CLUSTER_SIZE) || (cs & (cs - 1)))
        return QCOW2_ERR_INVALID_PARAM;
    while ((1ULL << cluster_bits) < cs)
        cluster_bits++;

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

    l1_size = div_round_up(size, cs * (cs / 8));
    if (l1_size * 8 > QCOW2_MAX_L1_BYTES)
        return QCOW2_ERR_TOO_LARGE;
    l1_clusters = div_round_up(l1_size * 8, cs);

    /* Size the refcount structures so that they cover every metadata
       cluster, themselves included. */
    rb_entries = cs * 8 / (1u << QCOW2_NEW_REFCOUNT_ORDER);
    for (;;) {
        const uint64_t need_rb = div_round_up(1 + rt_clusters + rb_count + l1_clusters, rb_entries);
        uint64_t       need_rt = div_round_up(need_rb * 8, cs);

        if (!need_rt)
            need_rt = 1;
        if ((need_rb == rb_count) && (need_rt == rt_clusters))
            break;
        rb_count    = need_rb;
        rt_clusters = need_rt;
    }
    if (rt_clusters * cs > QCOW2_MAX_REFTABLE_BYTES)
        return QCOW2_ERR_TOO_LARGE;

    total     = 1 + rt_clusters + rb_count + l1_clusters;
    rt_offset = cs;
    rb_offset = rt_offset + rt_clusters * cs;
    l1_offset = rb_offset + rb_count * cs;

    buf = (uint8_t *) calloc(1, (size_t) cs);
    if (!buf)
        return QCOW2_ERR_NO_MEMORY;

    put_be32(buf + H_MAGIC, QCOW2_MAGIC);
    put_be32(buf + H_VERSION, 3);
    put_be32(buf + H_CLUSTER_BITS, cluster_bits);
    put_be64(buf + H_SIZE, size);
    put_be32(buf + H_L1_SIZE, (uint32_t) l1_size);
    put_be64(buf + H_L1_OFFSET, l1_offset);
    put_be64(buf + H_RT_OFFSET, rt_offset);
    put_be32(buf + H_RT_CLUSTERS, (uint32_t) rt_clusters);
    put_be32(buf + H_REFCOUNT_ORDER, QCOW2_NEW_REFCOUNT_ORDER);
    put_be32(buf + H_HEADER_LENGTH, QCOW2_NEW_HEADER_LENGTH);
    buf[H_COMPRESSION_TYPE] = COMPRESSION_DEFLATE;

    ext = QCOW2_NEW_HEADER_LENGTH;
    if (name_len) {
        const uint32_t len = (uint32_t) strlen(format);

        put_be32(buf + ext, EXT_BACKING_FORMAT);
        put_be32(buf + ext + 4, len);
        memcpy(buf + ext + 8, format, len);
        ext += 8 + ((len + 7u) & ~7u);
    }
    /* The feature name table is optional; it is left out when the header
       cluster has no room for it. */
    if (ext + 8 + sizeof(feature_names) / sizeof(feature_names[0]) * FEATURE_NAME_ENTRY + 8 + name_len <= cs) {
        put_be32(buf + ext, EXT_FEATURE_TABLE);
        put_be32(buf + ext + 4, (uint32_t) (sizeof(feature_names) / sizeof(feature_names[0]) * FEATURE_NAME_ENTRY));
        ext += 8;
        for (size_t i = 0; i < sizeof(feature_names) / sizeof(feature_names[0]); i++) {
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
        put_be64(buf + H_BACKING_OFFSET, ext);
        put_be32(buf + H_BACKING_SIZE, (uint32_t) name_len);
        memcpy(buf + ext, params->backing_file, name_len);
    }

    errno = 0;
    fp    = plat_fopen(params->path, params->exclusive ? "w+bx" : "wb+");
    if (!fp) {
        free(buf);
        return (params->exclusive && (errno == EEXIST)) ? QCOW2_ERR_EXISTS : QCOW2_ERR_OPEN;
    }

    ret = file_write(fp, 0, buf, (size_t) cs);
    free(buf);
    buf = NULL;

    if (ret == QCOW2_OK) {
        buf = (uint8_t *) calloc((size_t) rt_clusters, (size_t) cs);
        if (!buf)
            ret = QCOW2_ERR_NO_MEMORY;
        for (uint64_t i = 0; (ret == QCOW2_OK) && (i < rb_count); i++)
            put_be64(buf + i * 8, rb_offset + i * cs);
        if (ret == QCOW2_OK)
            ret = file_write(fp, rt_offset, buf, (size_t) (rt_clusters * cs));
        free(buf);
        buf = NULL;
    }

    if (ret == QCOW2_OK) {
        buf = (uint8_t *) calloc((size_t) rb_count, (size_t) cs);
        if (!buf)
            ret = QCOW2_ERR_NO_MEMORY;
        for (uint64_t i = 0; (ret == QCOW2_OK) && (i < total); i++)
            put_be16(buf + i * 2, 1);
        if (ret == QCOW2_OK)
            ret = file_write(fp, rb_offset, buf, (size_t) (rb_count * cs));
        free(buf);
        buf = NULL;
    }

    if (ret == QCOW2_OK)
        ret = file_write_zeroes(fp, l1_offset, l1_clusters * cs);
    if ((fflush(fp) != 0) && (ret == QCOW2_OK))
        ret = QCOW2_ERR_IO;
    if ((fclose(fp) != 0) && (ret == QCOW2_OK))
        ret = QCOW2_ERR_IO;

    if (ret != QCOW2_OK)
        plat_remove((char *) params->path);
    return ret;
}

const char *
qcow2_strerror(int error)
{
    switch (error) {
        case QCOW2_OK:
            return "No error";
        case QCOW2_ERR_INVALID_PARAM:
            return "Invalid parameter";
        case QCOW2_ERR_OPEN:
            return "Cannot open the image file";
        case QCOW2_ERR_IO:
            return "Input/output error";
        case QCOW2_ERR_NOT_QCOW2:
            return "Not a QCOW2 image";
        case QCOW2_ERR_UNSUPPORTED:
            return "The image uses a QCOW2 feature that is not supported";
        case QCOW2_ERR_CORRUPT:
            return "The image metadata is corrupt";
        case QCOW2_ERR_NO_MEMORY:
            return "Out of memory";
        case QCOW2_ERR_READ_ONLY:
            return "The image is read-only";
        case QCOW2_ERR_RANGE:
            return "Access beyond the end of the image";
        case QCOW2_ERR_BACKING:
            return "Cannot open the backing file";
        case QCOW2_ERR_EXISTS:
            return "The file already exists";
        case QCOW2_ERR_TOO_LARGE:
            return "The image is too large";
        default:
            return "Unknown error";
    }
}
