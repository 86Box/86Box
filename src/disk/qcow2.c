/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 disk image backend: host I/O, reference counts, cluster
 *          mapping and guest I/O.
 *
 *          Reads and writes version 2 and 3 images as defined by QEMU's
 *          docs/interop/qcow2.rst: two-level cluster mapping with or
 *          without subclusters, reference counts of any width,
 *          copy-on-write of clusters shared with internal snapshots, zero
 *          clusters, deflate and zstd compressed clusters, and external
 *          data files. Encrypted images are refused. Metadata is written through in the
 *          order reference count increment, data, mapping, reference count
 *          decrement, so that an interrupted write can leak a cluster but
 *          never leave a mapped cluster without a reference. Free clusters
 *          inside the file are reused.
 *
 *          Opening and creating images is in qcow2_open.c; snapshots,
 *          checks, bitmaps and chain operations are in qcow2_meta.c.
 *          doc/specifications/qcow2-disk-images.md describes the whole.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#    include <winioctl.h>
#    include <io.h>
#else
#    include <fcntl.h>
#    include <unistd.h>
#endif
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include "qcow2_internal.h"

#ifdef IS_TEST
int        qcow2_test_writes_left     = -1;
int        qcow2_test_syncs           = 0;
int        qcow2_test_punches         = 0;
int        qcow2_test_unsynced_punches = 0;
static int test_unsynced              = 0; /* A write since the last sync. */
#endif

#ifdef ENABLE_QCOW2_LOG
int qcow2_do_log = ENABLE_QCOW2_LOG;

void
qcow2_log(const char *fmt, ...)
{
    va_list ap;

    if (qcow2_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#endif

uint16_t
qcow2_be16(const uint8_t *p)
{
    return (uint16_t) (((uint16_t) p[0] << 8) | p[1]);
}

uint32_t
qcow2_be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

uint64_t
qcow2_be64(const uint8_t *p)
{
    return ((uint64_t) qcow2_be32(p) << 32) | qcow2_be32(p + 4);
}

void
qcow2_put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t) (v >> 8);
    p[1] = (uint8_t) v;
}

void
qcow2_put_be32(uint8_t *p, uint32_t v)
{
    qcow2_put_be16(p, (uint16_t) (v >> 16));
    qcow2_put_be16(p + 2, (uint16_t) v);
}

void
qcow2_put_be64(uint8_t *p, uint64_t v)
{
    qcow2_put_be32(p, (uint32_t) (v >> 32));
    qcow2_put_be32(p + 4, (uint32_t) v);
}

uint64_t
qcow2_div_round_up(uint64_t value, uint64_t divisor)
{
    return (value / divisor) + ((value % divisor) ? 1 : 0);
}

char *
qcow2_strdup(const char *s)
{
    const size_t len = strlen(s) + 1;
    char        *d   = (char *) malloc(len);

    if (d)
        memcpy(d, s, len);
    return d;
}

void *
qcow2_malloc(uint64_t size)
{
    if (size > QCOW2_MAX_ALLOC)
        return NULL;
    return malloc((size_t) (size ? size : 1));
}

void *
qcow2_calloc(uint64_t count, uint64_t size)
{
    if ((count > QCOW2_MAX_ALLOC) || (size > QCOW2_MAX_ALLOC) || (size && (count > QCOW2_MAX_ALLOC / size)))
        return NULL;
    return calloc((size_t) (count ? count : 1), (size_t) (size ? size : 1));
}

/* Host file access. */

static int
file_seek(FILE *fp, uint64_t offset)
{
    if (offset > (uint64_t) INT64_MAX)
        return -1;
    return fseeko64(fp, (int64_t) offset, SEEK_SET);
}

int64_t
qcow2_file_length(FILE *fp)
{
    if (fseeko64(fp, 0, SEEK_END) != 0)
        return -1;
    return (int64_t) ftello64(fp);
}

/* The part of the range that lies past the end of the file reads as
   zeroes, as it does from a sparse file. */
int
qcow2_file_read(FILE *fp, uint64_t offset, void *buffer, size_t length)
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

int
qcow2_file_write(FILE *fp, uint64_t offset, const void *buffer, size_t length)
{
    if (!length)
        return QCOW2_OK;
    if ((file_seek(fp, offset) != 0) || (fwrite(buffer, 1, length, fp) != length)) {
        clearerr(fp);
        return QCOW2_ERR_IO;
    }

    return QCOW2_OK;
}

int
qcow2_file_write_zeroes(FILE *fp, uint64_t offset, uint64_t length)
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

/* A sync point: hands the buffered writes to the operating system, in
   order. Waiting for them to reach the host disk (fsync(), F_FULLFSYNC on
   macOS, _commit() on Windows) is left out for now; building with
   QCOW2_SYNC_TO_DISK defined does it. Without it, sync points protect
   against a crash of the emulator but not of the host. */
int
qcow2_file_sync(FILE *fp)
{
#ifdef IS_TEST
    qcow2_test_syncs++;
    test_unsynced = 0;
#endif
    if (fflush(fp) != 0)
        return QCOW2_ERR_IO;
#ifndef QCOW2_SYNC_TO_DISK
    return QCOW2_OK;
#elif defined(_WIN32)
    return (_commit(_fileno(fp)) == 0) ? QCOW2_OK : QCOW2_ERR_IO;
#elif defined(__APPLE__)
    /* fsync() on macOS leaves the data in the drive's cache. */
    if (fcntl(fileno(fp), F_FULLFSYNC) == 0)
        return QCOW2_OK;
    return (fsync(fileno(fp)) == 0) ? QCOW2_OK : QCOW2_ERR_IO;
#else
    return (fsync(fileno(fp)) == 0) ? QCOW2_OK : QCOW2_ERR_IO;
#endif
}

/* Returns the space of a freed range to the host file system where it can
   do so without changing the file size; failures are harmless. */
void
qcow2_file_punch(FILE *fp, uint64_t offset, uint64_t length)
{
#ifdef IS_TEST
    qcow2_test_punches++;
    qcow2_test_unsynced_punches += test_unsynced;
#endif
    if (fflush(fp) != 0)
        return;
#if defined(__linux__) && defined(FALLOC_FL_PUNCH_HOLE)
    (void) fallocate(fileno(fp), FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, (off_t) offset, (off_t) length);
#elif defined(__APPLE__) && defined(F_PUNCHHOLE)
    {
        fpunchhole_t hole;

        memset(&hole, 0, sizeof(hole));
        hole.fp_offset = (off_t) offset;
        hole.fp_length = (off_t) length;
        (void) fcntl(fileno(fp), F_PUNCHHOLE, &hole);
    }
#elif defined(_WIN32)
    {
        HANDLE                     handle = (HANDLE) _get_osfhandle(_fileno(fp));
        FILE_ZERO_DATA_INFORMATION zero;
        DWORD                      bytes;

        /* Only a sparse file gives the space back. Marking it sparse again
           is harmless. */
        if ((handle == INVALID_HANDLE_VALUE) || !qcow2_file_make_sparse(fp))
            return;
        zero.FileOffset.QuadPart      = (LONGLONG) offset;
        zero.BeyondFinalZero.QuadPart = (LONGLONG) (offset + length);
        (void) DeviceIoControl(handle, FSCTL_SET_ZERO_DATA, &zero, sizeof(zero), NULL, 0, &bytes, NULL);
    }
#else
    (void) offset;
    (void) length;
#endif
}

/* On Windows, ranges a file skips over take disk space unless the file is
   sparse; elsewhere files are sparse anyway. Returns 1 if it is. */
int
qcow2_file_make_sparse(FILE *fp)
{
#ifdef _WIN32
    HANDLE handle = (HANDLE) _get_osfhandle(_fileno(fp));
    DWORD  bytes;

    if (handle == INVALID_HANDLE_VALUE)
        return 0;
    return DeviceIoControl(handle, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &bytes, NULL) ? 1 : 0;
#else
    (void) fp;
    return 1;
#endif
}

int
qcow2_file_truncate(FILE *fp, uint64_t length)
{
    if (fflush(fp) != 0)
        return QCOW2_ERR_IO;
#ifdef _WIN32
    return (_chsize_s(_fileno(fp), (__int64) length) == 0) ? QCOW2_OK : QCOW2_ERR_IO;
#else
    return (ftruncate(fileno(fp), (off_t) length) == 0) ? QCOW2_OK : QCOW2_ERR_IO;
#endif
}

static int
q_write_fp(qcow2_t *q, FILE *fp, uint64_t offset, const void *buffer, size_t length)
{
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
#ifdef IS_TEST
    if (qcow2_test_writes_left == 0)
        return QCOW2_ERR_IO;
    if (qcow2_test_writes_left > 0)
        qcow2_test_writes_left--;
    test_unsynced = 1;
#endif
    return qcow2_file_write(fp, offset, buffer, length);
}

int
qcow2_q_write(qcow2_t *q, uint64_t offset, const void *buffer, size_t length)
{
    return q_write_fp(q, q->fp, offset, buffer, length);
}

int
qcow2_q_flush(qcow2_t *q)
{
    if (q->data_fp && (fflush(q->data_fp) != 0))
        return QCOW2_ERR_IO;
    return (fflush(q->fp) != 0) ? QCOW2_ERR_IO : QCOW2_OK;
}

static int
sync_files(qcow2_t *q)
{
    int ret = QCOW2_OK;

    if (q->data_fp)
        ret = qcow2_file_sync(q->data_fp);
    if (ret == QCOW2_OK)
        ret = qcow2_file_sync(q->fp);
    return ret;
}

static void punch_synced(qcow2_t *q);

/* Orders the steps of an allocating write (see qcow2_file_sync()). */
int
qcow2_barrier(qcow2_t *q)
{
    int ret;

    if (!q->safe_writes)
        return QCOW2_OK;
    ret = sync_files(q);
    if (ret == QCOW2_OK)
        punch_synced(q);
    return ret;
}

int
qcow2_load_table(qcow2_t *q, uint64_t offset, uint64_t entries, uint64_t **table)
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

    ret = qcow2_file_read(q->fp, offset, raw, (size_t) entries * 8);
    for (uint64_t i = 0; i < entries; i++)
        t[i] = qcow2_be64(raw + i * 8);
    free(raw);

    if (ret != QCOW2_OK) {
        free(t);
        return ret;
    }
    *table = t;
    return QCOW2_OK;
}

/* Writes a table padded with zeroes to whole clusters. */
int
qcow2_write_table(qcow2_t *q, uint64_t offset, const uint64_t *table, uint64_t entries, uint64_t clusters)
{
    uint8_t *buf = (uint8_t *) qcow2_calloc(clusters ? clusters : 1, q->cluster_size);
    int      ret;

    if (!buf)
        return QCOW2_ERR_NO_MEMORY;
    for (uint64_t i = 0; i < entries; i++)
        qcow2_put_be64(buf + i * 8, table[i]);
    ret = qcow2_q_write(q, offset, buf, (size_t) (clusters * q->cluster_size));
    free(buf);
    return ret;
}

/* Metadata cluster cache. Entries are written through: the cached copy
   never holds anything that is not already in the file. */

void
qcow2_cache_free(qcow2_cache_t *c)
{
    for (int i = 0; i < QCOW2_CACHE_SLOTS; i++) {
        free(c->data[i]);
        c->data[i]   = NULL;
        c->offset[i] = 0;
    }
}

void
qcow2_cache_clear(qcow2_cache_t *c)
{
    for (int i = 0; i < QCOW2_CACHE_SLOTS; i++)
        c->offset[i] = 0;
}

void
qcow2_cache_drop(qcow2_cache_t *c, uint64_t offset)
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
        c->data[victim] = (uint8_t *) qcow2_malloc(q->cluster_size);
        if (!c->data[victim])
            return -1;
    }
    c->offset[victim] = 0;
    return victim;
}

int
qcow2_cache_get(qcow2_t *q, qcow2_cache_t *c, uint64_t offset, uint8_t **table)
{
    int slot = cache_find(c, offset);
    int ret;

    if (slot < 0) {
        slot = cache_victim(q, c);
        if (slot < 0)
            return QCOW2_ERR_NO_MEMORY;
        ret = qcow2_file_read(q->fp, offset, c->data[slot], q->cluster_size);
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

    qcow2_cache_drop(c, offset);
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

uint64_t
qcow2_rb_get(const qcow2_t *q, const uint8_t *rb, uint64_t i)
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
            return qcow2_be16(rb + (i << 1));
        case 5:
            return qcow2_be32(rb + (i << 2));
        default:
            return qcow2_be64(rb + (i << 3));
    }
}

void
qcow2_rb_set(const qcow2_t *q, uint8_t *rb, uint64_t i, uint64_t value)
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
            qcow2_put_be16(rb + (i << 1), (uint16_t) value);
            break;
        case 5:
            qcow2_put_be32(rb + (i << 2), (uint32_t) value);
            break;
        default:
            qcow2_put_be64(rb + (i << 3), value);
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

int
qcow2_get_refcount(qcow2_t *q, uint64_t host, uint64_t *refcount)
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

    ret = qcow2_cache_get(q, &q->rb_cache, rb_off, &rb);
    if (ret == QCOW2_OK)
        *refcount = qcow2_rb_get(q, rb, cluster & ((1ULL << q->rb_bits) - 1));
    return ret;
}

static int
is_reserved(const qcow2_t *q, uint64_t offset)
{
    for (int i = 0; i < q->reserved_count; i++) {
        if ((offset >= q->reserved_start[i]) && (offset < q->reserved_end[i]))
            return 1;
    }
    return 0;
}

/* Finds count contiguous free clusters, the lowest that fit. Their
   reference counts are left at zero; the range stays reserved, so that
   nested allocations (refcount blocks) skip it, until unreserve(). */
static int
reserve_clusters(qcow2_t *q, uint64_t count, uint64_t *offset)
{
    const uint64_t cs         = q->cluster_size;
    uint64_t       start      = q->free_hint;
    uint64_t       first_free = 0;
    uint64_t       i          = 0;
    uint64_t       refcount;
    int            ret;

    if (q->reserved_count >= QCOW2_MAX_RESERVED)
        return QCOW2_ERR_CORRUPT;

    while (i < count) {
        const uint64_t at = start + i * cs;

        if (at + cs > QCOW2_MAX_HOST_OFFSET)
            return QCOW2_ERR_TOO_LARGE;
        ret = qcow2_get_refcount(q, at, &refcount);
        if (ret != QCOW2_OK)
            return ret;
        if (refcount || is_reserved(q, at)) {
            start = at + cs;
            i     = 0;
        } else {
            if (!first_free)
                first_free = at;
            i++;
        }
    }

    if (first_free == start)
        q->free_hint = start + count * cs;
    else if (first_free)
        q->free_hint = first_free;

    q->reserved_start[q->reserved_count] = start;
    q->reserved_end[q->reserved_count]   = start + count * cs;
    q->reserved_count++;
    *offset = start;
    return QCOW2_OK;
}

static void
unreserve(qcow2_t *q, uint64_t offset)
{
    for (int i = q->reserved_count - 1; i >= 0; i--) {
        if (q->reserved_start[i] == offset) {
            q->reserved_start[i] = q->reserved_start[q->reserved_count - 1];
            q->reserved_end[i]   = q->reserved_end[q->reserved_count - 1];
            q->reserved_count--;
            return;
        }
    }
}

static int
write_rt_entry(qcow2_t *q, uint64_t idx)
{
    uint8_t entry[8];

    qcow2_put_be64(entry, q->rt[idx]);
    return qcow2_q_write(q, q->rt_offset + idx * 8, entry, sizeof(entry));
}

static int grow_refcount_table(qcow2_t *q, uint64_t min_index);

/* Freed clusters become holes in the file only after a sync point that
   follows the metadata which stopped naming them; when sync points reach
   the host disk (QCOW2_SYNC_TO_DISK), a host crash then cannot leave a
   header, table or L2 entry naming space that already reads as zeroes,
   such as the old L1 table after a resize. They wait here for the next
   sync, which punches them; one allocated again meanwhile leaves the
   list, and one reserved for an allocation in progress is skipped. */
static void
punch_synced(qcow2_t *q)
{
    const uint64_t cs = q->cluster_size;

    for (int i = 0; i < q->freed_count; i++) {
        uint64_t run = q->freed_start[i];

        for (uint64_t at = q->freed_start[i]; at < q->freed_end[i]; at += cs) {
            if (is_reserved(q, at)) {
                if (at > run)
                    qcow2_file_punch(q->fp, run, at - run);
                run = at + cs;
            }
        }
        if (q->freed_end[i] > run)
            qcow2_file_punch(q->fp, run, q->freed_end[i] - run);
    }
    q->freed_count = 0;
}

/* Syncs the image, then punches the clusters freed so far. If the sync
   fails they are not punched: holes only save space. */
int
qcow2_punch_freed(qcow2_t *q)
{
    int ret;

    if (!q->freed_count)
        return QCOW2_OK;
    ret = sync_files(q);
    if (ret == QCOW2_OK)
        punch_synced(q);
    q->freed_count = 0;
    return ret;
}

/* Drops the clusters waiting to be punched, for when the reference counts
   are about to be replaced wholesale. */
void
qcow2_forget_freed(qcow2_t *q)
{
    q->freed_count = 0;
}

static void
freed_add(qcow2_t *q, uint64_t host)
{
    const uint64_t end = host + q->cluster_size;

    for (int i = 0; i < q->freed_count; i++) {
        if (q->freed_end[i] == host) {
            q->freed_end[i] = end;
            return;
        }
        if (q->freed_start[i] == end) {
            q->freed_start[i] = host;
            return;
        }
    }
    if (q->freed_count == QCOW2_MAX_FREED)
        (void) qcow2_punch_freed(q);
    q->freed_start[q->freed_count] = host;
    q->freed_end[q->freed_count]   = end;
    q->freed_count++;
}

/* A cluster that is allocated again must not be punched. */
static void
freed_remove(qcow2_t *q, uint64_t host)
{
    const uint64_t end = host + q->cluster_size;

    for (int i = 0; i < q->freed_count; i++) {
        const uint64_t range_end = q->freed_end[i];

        if ((host >= range_end) || (end <= q->freed_start[i]))
            continue;
        if (end < range_end) {
            if (q->freed_start[i] < host) {
                /* Split; without room the upper part is not punched. */
                if (q->freed_count < QCOW2_MAX_FREED) {
                    q->freed_start[q->freed_count] = end;
                    q->freed_end[q->freed_count]   = range_end;
                    q->freed_count++;
                }
                q->freed_end[i] = host;
            } else
                q->freed_start[i] = end;
        } else if (q->freed_start[i] < host)
            q->freed_end[i] = host;
        else {
            q->freed_count--;
            q->freed_start[i] = q->freed_start[q->freed_count];
            q->freed_end[i]   = q->freed_end[q->freed_count];
        }
        return;
    }
}

/* A cluster whose last reference went away. */
static void
cluster_freed(qcow2_t *q, uint64_t host)
{
    qcow2_cache_drop(&q->l2_cache, host);
    qcow2_cache_drop(&q->rb_cache, host);
    if (host < q->free_hint)
        q->free_hint = host;
    if (q->comp_next && ((q->comp_next & ~((uint64_t) q->cluster_size - 1)) == host))
        q->comp_next = 0;
    freed_add(q, host);
}

int
qcow2_update_refcount(qcow2_t *q, uint64_t host, int delta)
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

    if (!host && (delta < 0))
        return QCOW2_ERR_CORRUPT; /* The header is never freed. */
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
        if (ret != QCOW2_OK)
            goto out;
        ret = cache_put(q, &q->rb_cache, new_rb, NULL, &rb);
        if (ret != QCOW2_OK) {
            unreserve(q, new_rb);
            goto out;
        }

        /* A refcount block that covers itself counts itself before it is
           linked; otherwise it is counted in the block that covers it. */
        self = (((new_rb >> q->cluster_bits) >> q->rb_bits) == rt_idx);
        if (self)
            qcow2_rb_set(q, rb, (new_rb >> q->cluster_bits) & mask, 1);
        ret = qcow2_q_write(q, new_rb, rb, q->cluster_size);
        if (ret != QCOW2_OK) {
            qcow2_cache_drop(&q->rb_cache, new_rb);
            unreserve(q, new_rb);
            goto out;
        }
        if (!self)
            ret = qcow2_update_refcount(q, new_rb, 1);
        unreserve(q, new_rb);
        if (ret != QCOW2_OK)
            goto out;

        rb_off = q->rt[rt_idx] & REFT_OFFSET_MASK;
        if (!rb_off) {
            q->rt[rt_idx] = new_rb;
            ret           = write_rt_entry(q, rt_idx);
            if (ret != QCOW2_OK)
                goto out;
            rb_off = new_rb;
        }
    }

    ret = qcow2_cache_get(q, &q->rb_cache, rb_off, &rb);
    if (ret != QCOW2_OK)
        goto out;

    refcount = qcow2_rb_get(q, rb, cluster & mask);
    if (delta < 0) {
        if (refcount < (uint64_t) -delta) {
            ret = QCOW2_ERR_CORRUPT;
            goto out;
        }
    } else if ((q->refcount_max - refcount) < (uint64_t) delta) {
        ret = QCOW2_ERR_TOO_LARGE;
        goto out;
    }

    if (!refcount && (delta > 0))
        freed_remove(q, cluster << q->cluster_bits);
    qcow2_rb_set(q, rb, cluster & mask, refcount + (uint64_t) (int64_t) delta);
    rb_span(q, cluster & mask, &byte, &length);
    ret = qcow2_q_write(q, rb_off + byte, rb + byte, length);
    if (ret != QCOW2_OK)
        qcow2_cache_drop(&q->rb_cache, rb_off);
    else if ((delta < 0) && (refcount == (uint64_t) -delta))
        cluster_freed(q, cluster << q->cluster_bits);

out:
    q->rc_depth--;
    return ret;
}

int
qcow2_alloc_clusters(qcow2_t *q, uint64_t count, uint64_t *offset)
{
    uint64_t start;
    int      ret = reserve_clusters(q, count, &start);

    if (ret != QCOW2_OK)
        return ret;
    for (uint64_t i = 0; (ret == QCOW2_OK) && (i < count); i++)
        ret = qcow2_update_refcount(q, start + i * q->cluster_size, 1);
    unreserve(q, start);

    if (ret == QCOW2_OK)
        *offset = start;
    return ret;
}

int
qcow2_free_clusters(qcow2_t *q, uint64_t offset, uint64_t count)
{
    int ret = QCOW2_OK;

    for (uint64_t i = 0; (ret == QCOW2_OK) && (i < count); i++)
        ret = qcow2_update_refcount(q, offset + i * q->cluster_size, -1);
    return ret;
}

/* Moves the refcount table to a larger one. The header is switched to the
   new table only once the table and the reference counts of its own
   clusters are written. */
static int
grow_refcount_table(qcow2_t *q, uint64_t min_index)
{
    const uint64_t cs          = q->cluster_size;
    const uint64_t per_cluster = cs / 8;
    uint64_t       new_clusters;
    uint64_t       new_entries;
    uint64_t       new_off = 0;
    uint64_t       end;
    uint64_t      *new_rt;
    uint64_t      *old_rt;
    uint64_t       old_off;
    uint64_t       old_entries;
    uint32_t       old_clusters;
    uint8_t        hdr[12];
    int            ret;

    if (q->growing_rt)
        return QCOW2_ERR_CORRUPT;

    new_clusters = (uint64_t) q->rt_clusters + (q->rt_clusters >> 1) + 1;
    if (new_clusters < qcow2_div_round_up(min_index + 1, per_cluster))
        new_clusters = qcow2_div_round_up(min_index + 1, per_cluster);

    /* The new table must also cover itself and the refcount blocks that
       its own clusters may need; it is placed where the file ends. */
    end = (uint64_t) qcow2_file_length(q->fp);
    end = (end + cs - 1) & ~(cs - 1);
    if (end < q->free_hint)
        end = q->free_hint;
    for (int attempt = 0;; attempt++) {
        uint64_t last;

        if ((attempt > 64) || (new_clusters * cs > QCOW2_MAX_REFTABLE_BYTES))
            return QCOW2_ERR_TOO_LARGE;

        for (;;) {
            last = (end >> q->cluster_bits) + new_clusters + (new_clusters >> q->rb_bits) + 2;
            if ((last >> q->rb_bits) < new_clusters * per_cluster)
                break;
            new_clusters++;
            if (new_clusters * cs > QCOW2_MAX_REFTABLE_BYTES)
                return QCOW2_ERR_TOO_LARGE;
        }

        ret = reserve_clusters(q, new_clusters, &new_off);
        if (ret != QCOW2_OK)
            return ret;

        last = (new_off >> q->cluster_bits) + new_clusters + (new_clusters >> q->rb_bits) + 2;
        if ((last >> q->rb_bits) < new_clusters * per_cluster)
            break;
        unreserve(q, new_off);
        new_clusters++;
    }

    new_entries = new_clusters * per_cluster;
    new_rt      = (uint64_t *) calloc((size_t) new_entries, sizeof(uint64_t));
    if (!new_rt) {
        unreserve(q, new_off);
        return QCOW2_ERR_NO_MEMORY;
    }

    memcpy(new_rt, q->rt, (size_t) q->rt_entries * sizeof(uint64_t));
    ret = qcow2_write_table(q, new_off, new_rt, q->rt_entries, new_clusters);
    if (ret != QCOW2_OK) {
        unreserve(q, new_off);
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
        ret = qcow2_update_refcount(q, new_off + i * cs, 1);
    q->growing_rt = 0;
    unreserve(q, new_off);

    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK) {
        qcow2_put_be64(hdr, new_off);
        qcow2_put_be32(hdr + 8, (uint32_t) new_clusters);
        ret = qcow2_q_write(q, H_RT_OFFSET, hdr, sizeof(hdr));
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);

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

    return qcow2_free_clusters(q, old_off, old_clusters);
}

/* Marking corruption: a writable image in which a metadata violation was
   found gets the corrupt bit and becomes read-only, so that later writes
   cannot spread the damage. */
int
qcow2_check_corrupt(qcow2_t *q, int ret, const char *what)
{
    uint8_t field[8];

    if (q->read_only)
        return ret;

    if (ret == QCOW2_ERR_IO) {
        /* A metadata update may be half done; writing on could make it
           worse. Reopening finds the image consistent but for leaks. */
        pclog("QCOW2: %s: write failed (%s); no more writes to this image\n", q->path, what);
        q->read_only = 1;
        q->ro_reason |= QCOW2_RO_IO_ERROR;
        return ret;
    }
    if (ret != QCOW2_ERR_CORRUPT)
        return ret;

    pclog("QCOW2: %s: corrupt metadata (%s); marking the image corrupt\n", q->path, what);
    if (q->version >= 3) {
        q->incompatible |= INCOMPAT_CORRUPT;
        qcow2_put_be64(field, q->incompatible);
        if (qcow2_q_write(q, H_INCOMPATIBLE, field, sizeof(field)) == QCOW2_OK)
            (void) qcow2_q_flush(q);
    }
    q->read_only = 1;
    q->ro_reason |= QCOW2_RO_CORRUPT;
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

    qcow2_put_be64(entry, q->l1[idx]);
    return qcow2_q_write(q, q->l1_offset + idx * 8, entry, sizeof(entry));
}

int
qcow2_write_l1(qcow2_t *q)
{
    return qcow2_write_table(q, q->l1_offset, q->l1, q->l1_size,
                             qcow2_div_round_up((uint64_t) q->l1_size * 8, q->cluster_size));
}

int
qcow2_l2_read_entry(const qcow2_t *q, const uint8_t *table, uint64_t idx, uint64_t *entry, uint64_t *bitmap)
{
    const uint8_t *p = table + idx * q->l2_entry_bytes;

    *entry  = qcow2_be64(p);
    *bitmap = q->extl2 ? qcow2_be64(p + 8) : 0;
    return QCOW2_OK;
}

int
qcow2_decode(const qcow2_t *q, uint64_t entry, uint64_t bitmap, qcow2_cluster_t *c)
{
    uint64_t offset;

    memset(c, 0, sizeof(*c));
    c->entry = entry;

    if (entry & OFLAG_COMPRESSED) {
        if (q->data_name || (q->extl2 && bitmap))
            return QCOW2_ERR_CORRUPT;
        c->compressed = 1;
        return QCOW2_OK;
    }

    if (entry & (q->extl2 ? L2E_EXT_RESERVED : L2E_STD_RESERVED))
        return QCOW2_ERR_CORRUPT;
    offset = entry & L2E_OFFSET_MASK;
    if (offset & (q->cluster_size - 1))
        return QCOW2_ERR_CORRUPT;

    c->host     = offset;
    c->copied   = !!(entry & OFLAG_COPIED);
    c->has_host = offset || (q->data_name && c->copied);

    if (q->extl2) {
        c->alloc = (uint32_t) bitmap;
        c->zero  = (uint32_t) (bitmap >> 32);
        if ((c->alloc & c->zero) || (c->alloc && !c->has_host))
            return QCOW2_ERR_CORRUPT;
    } else if (entry & OFLAG_ZERO) {
        if (q->version < 3)
            return QCOW2_ERR_CORRUPT;
        c->zero = 1;
    } else
        c->alloc = c->has_host ? 1 : 0;

    return QCOW2_OK;
}

static void
encode(const qcow2_t *q, const qcow2_cluster_t *c, uint64_t *entry, uint64_t *bitmap)
{
    const uint64_t host = c->has_host ? (c->host | (c->copied ? OFLAG_COPIED : 0)) : 0;

    *bitmap = 0;
    if (q->extl2) {
        *entry  = host;
        *bitmap = c->alloc | ((uint64_t) c->zero << 32);
    } else if (c->zero & 1)
        *entry = OFLAG_ZERO | host;
    else if (c->alloc & 1)
        *entry = host;
    else
        *entry = 0;
}

static int
lookup(qcow2_t *q, uint64_t guest, qcow2_cluster_t *c)
{
    const uint64_t idx = l1_index(q, guest);
    uint64_t       l2_off;
    uint64_t       entry;
    uint64_t       bitmap;
    uint8_t       *table;
    int            ret;

    memset(c, 0, sizeof(*c));
    if (idx >= q->l1_size)
        return QCOW2_OK;

    l2_off = q->l1[idx] & L1E_OFFSET_MASK;
    if (!l2_off)
        return QCOW2_OK;
    if (l2_off & (q->cluster_size - 1))
        return QCOW2_ERR_CORRUPT;

    ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
    if (ret != QCOW2_OK)
        return ret;
    qcow2_l2_read_entry(q, table, l2_index(q, guest), &entry, &bitmap);
    return qcow2_decode(q, entry, bitmap, c);
}

static int
set_l2_raw(qcow2_t *q, uint64_t l2_off, uint64_t idx, uint64_t entry, uint64_t bitmap)
{
    uint8_t *table;
    uint8_t *p;
    int      ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);

    if (ret != QCOW2_OK)
        return ret;

    p = table + idx * q->l2_entry_bytes;
    qcow2_put_be64(p, entry);
    if (q->extl2)
        qcow2_put_be64(p + 8, bitmap);
    ret = qcow2_q_write(q, l2_off + idx * q->l2_entry_bytes, p, q->l2_entry_bytes);
    if (ret != QCOW2_OK)
        qcow2_cache_drop(&q->l2_cache, l2_off);
    return ret;
}

static int
set_l2_entry(qcow2_t *q, uint64_t l2_off, uint64_t idx, const qcow2_cluster_t *c)
{
    uint64_t entry;
    uint64_t bitmap;

    encode(q, c, &entry, &bitmap);
    return set_l2_raw(q, l2_off, idx, entry, bitmap);
}

void
qcow2_compressed_extent(const qcow2_t *q, uint64_t entry, uint64_t *offset, uint64_t *sectors)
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

    qcow2_compressed_extent(q, entry, &offset, &sectors);
    length = (size_t) (sectors * 512u - (offset & 511u));
    if ((offset < q->cluster_size) || (offset + length > QCOW2_MAX_HOST_OFFSET))
        return QCOW2_ERR_CORRUPT;

    ret = qcow2_file_read(q->fp, offset, q->comp_buf, length);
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
int
qcow2_free_compressed(qcow2_t *q, uint64_t entry)
{
    uint64_t offset;
    uint64_t sectors;
    uint64_t end;
    int      ret = QCOW2_OK;

    qcow2_compressed_extent(q, entry, &offset, &sectors);
    offset &= ~511ULL;
    end             = offset + sectors * 512u;
    q->decomp_valid = 0;

    for (uint64_t c = offset & ~((uint64_t) q->cluster_size - 1); (ret == QCOW2_OK) && (c < end); c += q->cluster_size)
        ret = qcow2_update_refcount(q, c, -1);
    return ret;
}

/* Drops the reference a standard cluster holds on its host cluster.
   Clusters in an external data file are not reference counted. */
static int
release_host(qcow2_t *q, const qcow2_cluster_t *c)
{
    if (c->compressed)
        return qcow2_free_compressed(q, c->entry);
    if (c->has_host && !q->data_name)
        return qcow2_update_refcount(q, c->host, -1);
    return QCOW2_OK;
}

/* Guest data in host clusters: in the image or in its data file. */

static FILE *
data_fp(const qcow2_t *q)
{
    return q->data_fp ? q->data_fp : q->fp;
}

static int
data_read(qcow2_t *q, uint64_t host, uint64_t guest, uint8_t *buffer, size_t length)
{
    (void) guest;
    return qcow2_file_read(data_fp(q), host, buffer, length);
}

/* data NULL writes zeroes. */
static int
data_write(qcow2_t *q, uint64_t host, uint64_t guest, const uint8_t *data, size_t length)
{
    (void) guest;
    return q_write_fp(q, data_fp(q), host, data ? data : q->zero_buf, length);
}

uint64_t
qcow2_backing_size(const qcow2_t *q)
{
    switch (q->backing_type) {
        case BACKING_QCOW2:
            return q->backing->size;
        case BACKING_RAW:
        case BACKING_VHD:
            return q->backing_size;
        default:
            return 0;
    }
}

/* Reads bytes [from, to) of a standard cluster as the guest sees them. */
static int
read_cluster_part(qcow2_t *q, const qcow2_cluster_t *c, uint64_t cluster_guest, uint64_t from, uint64_t to, uint8_t *buffer)
{
    int ret = QCOW2_OK;

    while ((ret == QCOW2_OK) && (from < to)) {
        const uint32_t sc  = (uint32_t) (from >> q->sc_bits);
        const uint32_t bit = 1u << sc;
        uint64_t       end = (uint64_t) (sc + 1) << q->sc_bits;
        size_t         n;

        /* Extend over following subclusters of the same kind. */
        while ((end < to) && (((c->alloc >> (end >> q->sc_bits)) & 1) == !!(c->alloc & bit))
               && (((c->zero >> (end >> q->sc_bits)) & 1) == !!(c->zero & bit)))
            end += (uint64_t) 1 << q->sc_bits;
        if (end > to)
            end = to;
        n = (size_t) (end - from);

        if (c->alloc & bit)
            ret = data_read(q, c->host + from, cluster_guest + from, buffer, n);
        else if (c->zero & bit)
            memset(buffer, 0, n);
        else
            ret = qcow2_backing_read(q, cluster_guest + from, buffer, n);

        buffer += n;
        from = end;
    }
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

        ret = qcow2_get_refcount(q, old, &refcount);
        if (ret != QCOW2_OK)
            return ret;
        if (!refcount)
            return QCOW2_ERR_CORRUPT;
        if (refcount == 1) {
            q->l1[idx] = old | OFLAG_COPIED;
            *l2_off    = old;
            return write_l1_entry(q, idx);
        }

        ret = qcow2_cache_get(q, &q->l2_cache, old, &table);
        if (ret != QCOW2_OK)
            return ret;
        memcpy(q->cow_buf, table, q->cluster_size);
    } else
        memset(q->cow_buf, 0, q->cluster_size);

    ret = qcow2_alloc_clusters(q, 1, &new_off);
    if (ret == QCOW2_OK)
        ret = qcow2_q_write(q, new_off, q->cow_buf, q->cluster_size);
    if (ret == QCOW2_OK)
        ret = cache_put(q, &q->l2_cache, new_off, q->cow_buf, NULL);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret != QCOW2_OK)
        return ret;

    q->l1[idx] = new_off | OFLAG_COPIED;
    ret        = write_l1_entry(q, idx);
    if (ret != QCOW2_OK)
        return ret;

    if (old) {
        qcow2_cache_drop(&q->l2_cache, old);
        ret = qcow2_update_refcount(q, old, -1);
    }

    *l2_off = new_off;
    return ret;
}

static uint32_t
sc_mask(uint32_t first, uint32_t last)
{
    return (uint32_t) ((((uint64_t) 2 << last) - 1) & ~(((uint64_t) 1 << first) - 1));
}

/* Writes length bytes at guest, within one cluster; data NULL writes
   zeroes. Allocates only the subclusters the write touches. */
static int
write_cluster(qcow2_t *q, uint64_t guest, const uint8_t *data, size_t length)
{
    const uint64_t  cs       = q->cluster_size;
    const uint64_t  in       = guest & (cs - 1);
    const uint64_t  cg       = guest - in;
    const uint64_t  idx      = l2_index(q, guest);
    const uint32_t  s0       = (uint32_t) (in >> q->sc_bits);
    const uint32_t  s1       = (uint32_t) ((in + length - 1) >> q->sc_bits);
    const uint32_t  touched  = sc_mask(s0, s1);
    const uint64_t  rs       = (uint64_t) s0 << q->sc_bits;
    const uint64_t  re       = (uint64_t) (s1 + 1) << q->sc_bits;
    int             in_place = 0;
    uint64_t        host;
    uint64_t        l2_off;
    uint64_t        entry;
    uint64_t        bitmap;
    uint64_t        refcount;
    uint64_t        from;
    uint64_t        to;
    uint8_t        *table;
    qcow2_cluster_t c;
    qcow2_cluster_t nc;
    int             ret;

    ret = prepare_l2(q, guest, &l2_off);
    if (ret == QCOW2_OK)
        ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
    if (ret != QCOW2_OK)
        return ret;
    qcow2_l2_read_entry(q, table, idx, &entry, &bitmap);
    ret = qcow2_decode(q, entry, bitmap, &c);
    if (ret != QCOW2_OK)
        return ret;

    if (c.compressed) {
        /* Decompress, merge, and store the whole cluster uncompressed. */
        ret = decompress_cluster(q, entry);
        if (ret != QCOW2_OK)
            return ret;
        memcpy(q->cow_buf, q->decomp_buf, (size_t) cs);
        if (data)
            memcpy(q->cow_buf + in, data, length);
        else
            memset(q->cow_buf + in, 0, length);

        memset(&nc, 0, sizeof(nc));
        ret = qcow2_alloc_clusters(q, 1, &nc.host);
        if (ret == QCOW2_OK)
            ret = qcow2_barrier(q);
        if (ret == QCOW2_OK)
            ret = data_write(q, nc.host, cg, q->cow_buf, (size_t) cs);
        if (ret == QCOW2_OK)
            ret = qcow2_barrier(q);
        if (ret != QCOW2_OK)
            return ret;
        nc.has_host = 1;
        nc.copied   = 1;
        nc.alloc    = q->sc_full;
        ret         = set_l2_entry(q, l2_off, idx, &nc);
        if (ret == QCOW2_OK)
            ret = qcow2_free_compressed(q, entry);
        return ret;
    }

    host = c.host;
    if (q->data_name) {
        /* Data files are not reference counted; guest offset = host offset. */
        in_place = 1;
        if (!c.has_host)
            host = cg;
    } else if (c.has_host) {
        if (c.copied)
            in_place = 1;
        else {
            ret = qcow2_get_refcount(q, host, &refcount);
            if (ret != QCOW2_OK)
                return ret;
            if (!refcount)
                return QCOW2_ERR_CORRUPT;
            in_place = (refcount == 1);
        }
    }

    nc          = c;
    nc.has_host = 1;
    nc.copied   = 1;
    nc.alloc |= touched;
    nc.zero &= ~touched;

    if (in_place) {
        uint64_t new_entry;
        uint64_t new_bitmap;

        nc.host = host;
        if (!(touched & ~c.alloc))
            ret = data_write(q, host + in, guest, data, length);
        else {
            /* Fill the touched subclusters around the request from what
               they read as now (zeroes, the backing file). */
            ret = read_cluster_part(q, &c, cg, rs, in, q->cow_buf + rs);
            if (ret == QCOW2_OK)
                ret = read_cluster_part(q, &c, cg, in + length, re, q->cow_buf + in + length);
            if (ret != QCOW2_OK)
                return ret;
            if (data)
                memcpy(q->cow_buf + in, data, length);
            else
                memset(q->cow_buf + in, 0, length);
            ret = data_write(q, host + rs, cg + rs, q->cow_buf + rs, (size_t) (re - rs));
        }
        if (ret != QCOW2_OK)
            return ret;

        encode(q, &nc, &new_entry, &new_bitmap);
        if ((new_entry == entry) && (new_bitmap == bitmap))
            return QCOW2_OK;
        ret = qcow2_barrier(q);
        if (ret == QCOW2_OK)
            ret = set_l2_raw(q, l2_off, idx, new_entry, new_bitmap);
        return ret;
    }

    /* A new host cluster. A shared one is copied whole, keeping its other
       subclusters; otherwise only the touched subclusters are written. */
    if (c.has_host) {
        from = 0;
        to   = cs;
    } else {
        from = rs;
        to   = re;
    }
    ret = read_cluster_part(q, &c, cg, from, in, q->cow_buf + from);
    if (ret == QCOW2_OK)
        ret = read_cluster_part(q, &c, cg, in + length, to, q->cow_buf + in + length);
    if (ret != QCOW2_OK)
        return ret;
    if (data)
        memcpy(q->cow_buf + in, data, length);
    else
        memset(q->cow_buf + in, 0, length);

    ret = qcow2_alloc_clusters(q, 1, &nc.host);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK)
        ret = data_write(q, nc.host + from, cg + from, q->cow_buf + from, (size_t) (to - from));
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK)
        ret = set_l2_entry(q, l2_off, idx, &nc);
    if ((ret == QCOW2_OK) && c.has_host)
        ret = qcow2_update_refcount(q, c.host, -1);
    return ret;
}

static int
check_range(const qcow2_t *q, uint64_t offset, uint64_t length)
{
    return ((offset <= q->size) && (length <= q->size - offset)) ? QCOW2_OK : QCOW2_ERR_RANGE;
}

int
qcow2_read_raw(qcow2_t *q, uint64_t offset, void *buffer, size_t length)
{
    const uint64_t cs = q->cluster_size;
    uint8_t       *p  = (uint8_t *) buffer;
    int            ret;

    ret = check_range(q, offset, length);
    while ((ret == QCOW2_OK) && length) {
        const uint64_t  in    = offset & (cs - 1);
        size_t          chunk = ((cs - in) < length) ? (size_t) (cs - in) : length;
        qcow2_cluster_t c;

        ret = lookup(q, offset, &c);
        if (ret != QCOW2_OK)
            break;

        if (c.compressed) {
            ret = decompress_cluster(q, c.entry);
            if (ret == QCOW2_OK)
                memcpy(p, q->decomp_buf + in, chunk);
        } else if ((c.alloc == q->sc_full) && (chunk == cs - in)) {
            /* Read runs of contiguous, fully allocated clusters at once. */
            while (chunk < length) {
                const size_t    next = ((length - chunk) < cs) ? (length - chunk) : (size_t) cs;
                qcow2_cluster_t n;

                if ((lookup(q, offset + chunk, &n) != QCOW2_OK) || n.compressed || (n.alloc != q->sc_full)
                    || (n.host != c.host + in + chunk))
                    break;
                chunk += next;
            }
            ret = data_read(q, c.host + in, offset, p, chunk);
        } else
            ret = read_cluster_part(q, &c, offset - in, in, in + chunk, p);

        p += chunk;
        offset += chunk;
        length -= chunk;
    }

    return ret;
}

int
qcow2_read(qcow2_t *q, uint64_t offset, void *buffer, size_t length)
{
    if (!q || (!buffer && length))
        return QCOW2_ERR_INVALID_PARAM;
    return qcow2_check_corrupt(q, qcow2_read_raw(q, offset, buffer, length), "while reading");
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
    if (q->backing_missing)
        return QCOW2_ERR_BACKING;
    ret = check_range(q, offset, length);
    if (ret == QCOW2_OK)
        qcow2_bitmaps_mark(q, offset, length);

    while ((ret == QCOW2_OK) && length) {
        const uint64_t in    = offset & ((uint64_t) q->cluster_size - 1);
        const size_t   chunk = ((q->cluster_size - in) < length) ? (size_t) (q->cluster_size - in) : length;

        ret = write_cluster(q, offset, p, chunk);
        p += chunk;
        offset += chunk;
        length -= chunk;
    }

    return qcow2_check_corrupt(q, ret, "while writing");
}

/* Whether bytes [from, to) of a cluster already read as zeroes without
   reading data. */
static int
reads_as_zero(const qcow2_t *q, const qcow2_cluster_t *c, uint64_t cluster_guest, uint64_t from, uint64_t to)
{
    const uint32_t mask = sc_mask((uint32_t) (from >> q->sc_bits), (uint32_t) ((to - 1) >> q->sc_bits));

    if (c->compressed || (c->alloc & mask))
        return 0;
    if (!(mask & ~c->zero))
        return 1;
    /* The rest is unallocated: zeroes unless the backing file has data. */
    return cluster_guest + from >= qcow2_backing_size(q);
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
    if (q->backing_missing)
        return QCOW2_ERR_BACKING;
    ret = check_range(q, offset, length);
    if (ret == QCOW2_OK)
        qcow2_bitmaps_mark(q, offset, length);

    while ((ret == QCOW2_OK) && length) {
        const uint64_t  cs    = q->cluster_size;
        const uint64_t  in    = offset & (cs - 1);
        uint64_t        chunk = ((cs - in) < length) ? (cs - in) : length;
        const uint64_t  idx   = l1_index(q, offset);
        const uint64_t  cg    = offset - in;
        uint64_t        refcount;
        uint64_t        l2_off;
        qcow2_cluster_t c;
        qcow2_cluster_t nc;

        /* Without a backing file, a missing L2 table already reads as zeroes. */
        if ((q->backing_type == BACKING_NONE) && (idx < q->l1_size) && !(q->l1[idx] & L1E_OFFSET_MASK)) {
            const uint64_t span = l2_span - (offset & (l2_span - 1));

            chunk = (span < length) ? span : length;
            goto next;
        }

        ret = lookup(q, offset, &c);
        if (ret != QCOW2_OK)
            break;
        if (reads_as_zero(q, &c, cg, in, in + chunk))
            goto next;

        if ((q->version < 3) || q->data_raw || (c.compressed && (chunk < cs))) {
            /* Version 2 has no zero flag; a raw data file must hold the
               zeroes itself. */
            ret = write_cluster(q, offset, NULL, (size_t) chunk);
            goto next;
        }

        if (chunk == cs) {
            ret = prepare_l2(q, offset, &l2_off);
            if (ret != QCOW2_OK)
                break;

            memset(&nc, 0, sizeof(nc));
            nc.zero = q->sc_full;
            if (c.has_host && !c.compressed) {
                /* A host cluster that is not shared stays attached for reuse. */
                refcount = 1;
                if (!c.copied && !q->data_name)
                    ret = qcow2_get_refcount(q, c.host, &refcount);
                if (ret != QCOW2_OK)
                    break;
                if (refcount == 1) {
                    nc.has_host = 1;
                    nc.host     = c.host;
                    nc.copied   = 1;
                }
            }
            ret = set_l2_entry(q, l2_off, l2_index(q, offset), &nc);
            if ((ret == QCOW2_OK) && !nc.has_host)
                ret = release_host(q, &c);
        } else if (q->extl2) {
            /* Whole subclusters get the zero bit; partial ones zeroes. */
            const uint64_t sc    = (uint64_t) 1 << q->sc_bits;
            const uint64_t first = (in + sc - 1) & ~(sc - 1);
            const uint64_t last  = (in + chunk) & ~(sc - 1);

            if (last <= first)
                ret = write_cluster(q, offset, NULL, (size_t) chunk);
            else {
                if (first > in)
                    ret = write_cluster(q, offset, NULL, (size_t) (first - in));
                if ((ret == QCOW2_OK) && (last < in + chunk))
                    ret = write_cluster(q, cg + last, NULL, (size_t) (in + chunk - last));
            }
            if ((ret == QCOW2_OK) && (last > first)) {
                const uint32_t mask = sc_mask((uint32_t) (first >> q->sc_bits), (uint32_t) ((last >> q->sc_bits) - 1));

                ret = prepare_l2(q, offset, &l2_off);
                if (ret == QCOW2_OK)
                    ret = lookup(q, offset, &nc);
                if (ret == QCOW2_OK) {
                    nc.alloc &= ~mask;
                    nc.zero |= mask;
                    ret = set_l2_entry(q, l2_off, l2_index(q, offset), &nc);
                }
            }
        } else
            ret = write_cluster(q, offset, NULL, (size_t) chunk);

next:
        offset += chunk;
        length -= chunk;
    }

    return qcow2_check_corrupt(q, ret, "while zeroing");
}

int
qcow2_discard(qcow2_t *q, uint64_t offset, uint64_t length)
{
    int ret;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (q->backing_missing)
        return QCOW2_ERR_BACKING;
    ret = check_range(q, offset, length);
    if (ret == QCOW2_OK)
        qcow2_bitmaps_mark(q, offset, length);

    while ((ret == QCOW2_OK) && length) {
        const uint64_t  cs      = q->cluster_size;
        const uint64_t  in      = offset & (cs - 1);
        const uint64_t  chunk   = ((cs - in) < length) ? (cs - in) : length;
        const uint64_t  cg      = offset - in;
        const uint64_t  sc      = (uint64_t) 1 << q->sc_bits;
        const int       backing = (q->backing_type != BACKING_NONE);
        uint64_t        first   = (in + sc - 1) & ~(sc - 1);
        uint64_t        last    = (in + chunk) & ~(sc - 1);
        uint32_t        mask;
        uint64_t        l2_off;
        qcow2_cluster_t c;
        qcow2_cluster_t nc;

        /* The last cluster of the image counts as whole up to its end. */
        if (offset + chunk == q->size)
            last = (in + chunk + sc - 1) & ~(sc - 1);
        if ((last <= first) || ((q->version < 3) && backing))
            goto next;
        mask = sc_mask((uint32_t) (first >> q->sc_bits), (uint32_t) ((last >> q->sc_bits) - 1));

        ret = lookup(q, offset, &c);
        if (ret != QCOW2_OK)
            break;
        if (c.compressed && (mask != q->sc_full))
            goto next;
        if (!c.compressed && !(c.alloc & mask) && (backing ? !(mask & ~c.zero) : !(c.zero & mask)))
            goto next;

        if (q->data_raw) {
            /* The data file must stay a valid raw image: zero it there. A
               cluster without a host offset (a zero cluster) already reads
               as zeroes and names nothing in the data file to zero. */
            if (c.has_host) {
                ret = data_write(q, c.host + first, cg + first, NULL, (size_t) (last - first));
                if (ret == QCOW2_OK)
                    qcow2_file_punch(q->data_fp, c.host + first, last - first);
            }
            goto next;
        }

        ret = prepare_l2(q, offset, &l2_off);
        if (ret != QCOW2_OK)
            break;

        nc = c;
        if (c.compressed)
            memset(&nc, 0, sizeof(nc));
        nc.alloc &= ~mask;
        if (backing)
            nc.zero |= mask;
        else
            nc.zero &= ~mask;
        if (!nc.alloc) {
            nc.has_host = 0;
            nc.copied   = 0;
        }
        ret = set_l2_entry(q, l2_off, l2_index(q, offset), &nc);
        if ((ret == QCOW2_OK) && c.has_host && !nc.has_host) {
            if (q->data_name)
                qcow2_file_punch(q->data_fp, c.host, cs);
            else
                ret = release_host(q, &c);
        } else if ((ret == QCOW2_OK) && c.compressed)
            ret = release_host(q, &c);

next:
        offset += chunk;
        length -= chunk;
    }

    return qcow2_check_corrupt(q, ret, "while discarding");
}

static int
compress_cluster(qcow2_t *q, size_t *out_length)
{
    const size_t limit = q->cluster_size - 512u;

    if (q->compression_type == COMPRESSION_ZSTD) {
#ifdef QCOW2_HAVE_ZSTD
        const size_t n = ZSTD_compress(q->comp_buf, limit, q->cow_buf, q->cluster_size, 3);

        if (ZSTD_isError(n))
            return 0;
        *out_length = n;
        return 1;
#else
        return 0;
#endif
    } else {
        z_stream strm;
        int      ok;

        /* A 4 KiB window, as QEMU uses. */
        memset(&strm, 0, sizeof(strm));
        if (deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -12, 9, Z_DEFAULT_STRATEGY) != Z_OK)
            return 0;
        strm.next_in   = q->cow_buf;
        strm.avail_in  = q->cluster_size;
        strm.next_out  = q->comp_buf;
        strm.avail_out = (uInt) limit;
        ok             = (deflate(&strm, Z_FINISH) == Z_STREAM_END);
        *out_length    = limit - strm.avail_out;
        deflateEnd(&strm);
        return ok;
    }
}

/* Compresses one cluster and stores it compressed if that saves at least
   a sector; *stored says whether it did. */
int
qcow2_try_compress(qcow2_t *q, uint64_t offset, const void *buffer, size_t length, int *stored)
{
    const uint64_t  cs    = q ? q->cluster_size : 0;
    const uint32_t  shift = q ? 62u - (q->cluster_bits - 8u) : 0;
    uint64_t        place;
    uint64_t        sectors;
    uint64_t        l2_off;
    size_t          out_length = 0;
    qcow2_cluster_t c;
    int             ret;

    *stored = 0;
    if (!q || !buffer)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if ((offset & (cs - 1)) || !length || (length > cs) || ((length < cs) && (offset + length != q->size)))
        return QCOW2_ERR_INVALID_PARAM;
    ret = check_range(q, offset, length);
    if (ret != QCOW2_OK)
        return ret;
    if (q->data_name)
        return QCOW2_ERR_UNSUPPORTED; /* The format forbids compressed clusters there. */

    memset(q->cow_buf, 0, (size_t) cs);
    memcpy(q->cow_buf, buffer, length);
    if (!compress_cluster(q, &out_length))
        return QCOW2_OK;

    qcow2_bitmaps_mark(q, offset, length);

    /* Extents are packed byte by byte after the previous one when it fits
       in the same cluster; each host cluster an extent touches holds one
       reference for it. */
    if (q->comp_next && ((q->comp_next & ~(cs - 1)) == ((q->comp_next + out_length - 1) & ~(cs - 1)))) {
        place = q->comp_next;
        ret   = qcow2_update_refcount(q, place & ~(cs - 1), 1);
    } else
        ret = qcow2_alloc_clusters(q, qcow2_div_round_up(out_length, cs), &place);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK)
        ret = qcow2_q_write(q, place, q->comp_buf, out_length);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret != QCOW2_OK)
        return qcow2_check_corrupt(q, ret, "while writing a compressed cluster");
    q->comp_next = ((place + out_length) & (cs - 1)) ? (place + out_length) : 0;

    ret = prepare_l2(q, offset, &l2_off);
    if (ret == QCOW2_OK)
        ret = lookup(q, offset, &c);
    if (ret == QCOW2_OK) {
        sectors = ((place + out_length - 1) >> 9) - (place >> 9);
        ret     = set_l2_raw(q, l2_off, l2_index(q, offset), place | (sectors << shift) | OFLAG_COMPRESSED, 0);
    }
    if (ret == QCOW2_OK)
        ret = release_host(q, &c);
    q->decomp_valid = 0;
    if (ret == QCOW2_OK)
        *stored = 1;
    return qcow2_check_corrupt(q, ret, "while writing a compressed cluster");
}

int
qcow2_write_compressed(qcow2_t *q, uint64_t offset, const void *buffer, size_t length)
{
    int stored = 0;
    int ret    = qcow2_try_compress(q, offset, buffer, length, &stored);

    /* Data that does not compress is stored normally. */
    if ((ret == QCOW2_OK) && !stored)
        ret = qcow2_write(q, offset, buffer, length);
    return ret;
}

/* For compaction: the guest offset of an L2 entry is unknown there, so
   these work on what the L2 tables hold. */
int
qcow2_lookup(qcow2_t *q, uint64_t guest, qcow2_cluster_t *c)
{
    return lookup(q, guest, c);
}

int
qcow2_set_l2(qcow2_t *q, uint64_t l2_off, uint64_t idx, uint64_t entry, uint64_t bitmap)
{
    return set_l2_raw(q, l2_off, idx, entry, bitmap);
}

int
qcow2_set_mapping(qcow2_t *q, uint64_t guest, const qcow2_cluster_t *c)
{
    uint64_t l2_off;
    int      ret = prepare_l2(q, guest, &l2_off);

    if (ret == QCOW2_OK)
        ret = set_l2_entry(q, l2_off, l2_index(q, guest), c);
    return ret;
}

int
qcow2_release_host(qcow2_t *q, const qcow2_cluster_t *c)
{
    return release_host(q, c);
}

int
qcow2_data_read(qcow2_t *q, uint64_t host, uint64_t guest, uint8_t *buffer, size_t length)
{
    return data_read(q, host, guest, buffer, length);
}

int
qcow2_data_write(qcow2_t *q, uint64_t host, uint64_t guest, const uint8_t *data, size_t length)
{
    return data_write(q, host, guest, data, length);
}

int
qcow2_flush(qcow2_t *q)
{
    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    return qcow2_q_flush(q);
}

int
qcow2_sync_stream(FILE *fp)
{
    return fp ? qcow2_file_sync(fp) : QCOW2_ERR_INVALID_PARAM;
}

int
qcow2_syncs_to_disk(void)
{
#ifdef QCOW2_SYNC_TO_DISK
    return 1;
#else
    return 0;
#endif
}

int
qcow2_sync(qcow2_t *q)
{
    int ret;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    ret = qcow2_q_flush(q);
    if ((ret == QCOW2_OK) && !q->read_only) {
        ret = sync_files(q);
        if (ret == QCOW2_OK)
            punch_synced(q);
    }
    return ret;
}

/* Writes size, L1 size and L1 offset in one header write. */
int
qcow2_write_size_l1(qcow2_t *q, uint64_t size, uint32_t l1_size, uint64_t l1_offset)
{
    uint8_t hdr[24];
    int     ret;

    qcow2_put_be64(hdr, size);
    qcow2_put_be32(hdr + (H_CRYPT_METHOD - H_SIZE), 0);
    qcow2_put_be32(hdr + (H_L1_SIZE - H_SIZE), l1_size);
    qcow2_put_be64(hdr + (H_L1_OFFSET - H_SIZE), l1_offset);
    ret = qcow2_q_write(q, H_SIZE, hdr, sizeof(hdr));
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    return ret;
}

/* Makes the active L1 table at least need_l1 entries long, in place when
   its last cluster has room, otherwise in a new place. The header is not
   changed; *old_offset and *old_clusters are set when the table moved. */
static int
resize_l1(qcow2_t *q, uint64_t need_l1, uint64_t *old_offset, uint64_t *old_clusters)
{
    const uint64_t clusters = qcow2_div_round_up((uint64_t) q->l1_size * 8, q->cluster_size);
    uint64_t      *new_l1;
    uint64_t       new_offset;
    int            ret;

    *old_offset   = 0;
    *old_clusters = 0;
    if (need_l1 <= q->l1_size)
        return QCOW2_OK;
    if (need_l1 * 8 > QCOW2_MAX_L1_BYTES)
        return QCOW2_ERR_TOO_LARGE;

    new_l1 = (uint64_t *) calloc((size_t) need_l1, sizeof(uint64_t));
    if (!new_l1)
        return QCOW2_ERR_NO_MEMORY;
    memcpy(new_l1, q->l1, (size_t) q->l1_size * sizeof(uint64_t));

    if (q->l1_offset && (need_l1 <= clusters * (q->cluster_size / 8))) {
        /* The table's last cluster has room: clear the new entries. */
        ret        = qcow2_file_write_zeroes(q->fp, q->l1_offset + (uint64_t) q->l1_size * 8, (need_l1 - q->l1_size) * 8);
        new_offset = q->l1_offset;
    } else {
        const uint64_t new_clusters = qcow2_div_round_up(need_l1 * 8, q->cluster_size);

        ret = qcow2_alloc_clusters(q, new_clusters, &new_offset);
        if (ret == QCOW2_OK)
            ret = qcow2_write_table(q, new_offset, new_l1, need_l1, new_clusters);
        if (ret == QCOW2_OK) {
            *old_offset   = q->l1_offset;
            *old_clusters = clusters;
        }
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret != QCOW2_OK) {
        free(new_l1);
        return ret;
    }

    free(q->l1);
    q->l1        = new_l1;
    q->l1_size   = (uint32_t) need_l1;
    q->l1_offset = new_offset;
    return QCOW2_OK;
}

int
qcow2_grow(qcow2_t *q, uint64_t new_size)
{
    const uint64_t l2_cover = q ? 1ULL << (q->cluster_bits + q->l2_bits) : 0;
    const uint32_t old_l1   = q ? q->l1_size : 0;
    uint64_t       old_size;
    uint64_t       old_offset;
    uint64_t       old_clusters;
    int            ret;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (new_size == q->size)
        return QCOW2_OK;
    if ((new_size < q->size) || (new_size & 511u))
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (!qcow2_bitmaps_resizable(q))
        return QCOW2_ERR_UNSUPPORTED; /* Bitmaps that are not understood keep their size. */
    if (q->nb_snapshots) {
        /* Version 2 snapshots record no size of their own. */
        if (q->version < 3)
            return QCOW2_ERR_UNSUPPORTED;
        ret = qcow2_snapshots_record_sizes(q);
        if (ret != QCOW2_OK)
            return ret;
    }
    if (q->data_raw && q->data_fp) {
        /* The raw data file is a disk image of its own: keep its size. */
        int64_t data_length = qcow2_file_length(q->data_fp);

        if ((data_length >= 0) && ((uint64_t) data_length < new_size)) {
            ret = qcow2_file_truncate(q->data_fp, new_size);
            if (ret != QCOW2_OK)
                return ret;
        }
    }

    ret = resize_l1(q, qcow2_div_round_up(new_size, l2_cover), &old_offset, &old_clusters);
    if (ret == QCOW2_OK)
        ret = qcow2_write_size_l1(q, new_size, q->l1_size, q->l1_offset);
    if (ret != QCOW2_OK) {
        if (q->l1_size != old_l1) {
            /* The header still names the old table, which is intact. */
            q->l1_size = old_l1;
            if (old_offset)
                q->l1_offset = old_offset;
        }
        return ret;
    }

    old_size = q->size;
    q->size  = new_size;
    if (old_offset)
        ret = qcow2_free_clusters(q, old_offset, old_clusters);
    if (ret == QCOW2_OK)
        ret = qcow2_bitmaps_resize(q, old_size);

    /* The new space reads as zeroes: neither data left in the last cluster
       by a shrink nor a longer backing file may show through. */
    if (ret == QCOW2_OK) {
        uint64_t end = (old_size + q->cluster_size - 1) & ~((uint64_t) q->cluster_size - 1);

        if (end < qcow2_backing_size(q))
            end = qcow2_backing_size(q);
        if (end > new_size)
            end = new_size;
        if (end > old_size)
            ret = qcow2_write_zeroes(q, old_size, end - old_size);
    }
    return ret;
}

/* The end of the last cluster in use, for truncation. */
static int
used_end(qcow2_t *q, uint64_t *end)
{
    *end = q->cluster_size;
    for (uint64_t i = q->rt_entries; i-- > 0;) {
        const uint64_t rb_off = q->rt[i] & REFT_OFFSET_MASK;
        uint8_t       *rb;
        int            ret;

        if (!rb_off)
            continue;
        ret = qcow2_cache_get(q, &q->rb_cache, rb_off, &rb);
        if (ret != QCOW2_OK)
            return ret;
        for (uint64_t j = (1ULL << q->rb_bits); j-- > 0;) {
            if (qcow2_rb_get(q, rb, j)) {
                *end = (((i << q->rb_bits) + j + 1) << q->cluster_bits);
                return QCOW2_OK;
            }
        }
    }
    return QCOW2_OK;
}

/* Gives clusters at the end of the file that are no longer used back to
   the host file system. */
int
qcow2_trim_file(qcow2_t *q)
{
    uint64_t end;
    int64_t  length;
    int      ret;

    if (q->read_only || !q->rt)
        return QCOW2_OK;
    ret = used_end(q, &end);
    if (ret != QCOW2_OK)
        return ret;
    length = qcow2_file_length(q->fp);
    if ((length > 0) && ((uint64_t) length > end)) {
        /* Like a punch, the cut waits until nothing on disk names the space. */
        ret = qcow2_q_flush(q);
        if (ret == QCOW2_OK)
            ret = sync_files(q);
        if (ret != QCOW2_OK)
            return ret;
        punch_synced(q);
        ret = qcow2_file_truncate(q->fp, end);
        if (ret == QCOW2_OK)
            q->comp_next = 0;
    }
    return ret;
}

int
qcow2_shrink(qcow2_t *q, uint64_t new_size)
{
    uint64_t old_size;
    uint64_t l2_cover;
    uint64_t new_l1;
    uint64_t first;
    int      ret = QCOW2_OK;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (new_size == q->size)
        return QCOW2_OK;
    if ((new_size > q->size) || (new_size & 511u) || !new_size)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (!qcow2_bitmaps_resizable(q))
        return QCOW2_ERR_UNSUPPORTED;
    if (q->nb_snapshots) {
        if (q->version < 3)
            return QCOW2_ERR_UNSUPPORTED;
        ret = qcow2_snapshots_record_sizes(q);
        if (ret != QCOW2_OK)
            return ret;
    }

    /* Discard whole clusters past the new end, then drop the L2 tables that
       now map nothing. Data in the last, partial cluster stays. */
    l2_cover = 1ULL << (q->cluster_bits + q->l2_bits);
    first    = (new_size + q->cluster_size - 1) & ~((uint64_t) q->cluster_size - 1);
    if (first < q->size) {
        const int saved = q->backing_type;

        /* Past the new end nothing may read through to a backing file. */
        q->backing_type = BACKING_NONE;
        ret             = qcow2_discard(q, first, q->size - first);
        q->backing_type = saved;
    }

    new_l1 = qcow2_div_round_up(new_size, l2_cover);
    for (uint64_t i = new_l1; (ret == QCOW2_OK) && (i < q->l1_size); i++) {
        const uint64_t l2_off = q->l1[i] & L1E_OFFSET_MASK;

        if (!l2_off)
            continue;
        q->l1[i] = 0;
        ret      = write_l1_entry(q, i);
        if (ret == QCOW2_OK) {
            qcow2_cache_drop(&q->l2_cache, l2_off);
            ret = qcow2_update_refcount(q, l2_off, -1);
        }
    }
    if (ret == QCOW2_OK)
        ret = qcow2_write_size_l1(q, new_size, (uint32_t) new_l1, q->l1_offset);
    if (ret != QCOW2_OK)
        return qcow2_check_corrupt(q, ret, "while shrinking");

    old_size   = q->size;
    q->size    = new_size;
    q->l1_size = (uint32_t) new_l1;
    ret        = qcow2_bitmaps_resize(q, old_size);
    if ((ret == QCOW2_OK) && q->data_raw && q->data_fp)
        ret = qcow2_file_truncate(q->data_fp, new_size);
    if (ret == QCOW2_OK)
        ret = qcow2_trim_file(q);
    return ret;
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

qcow2_t *
qcow2_get_backing(const qcow2_t *q)
{
    return (q && (q->backing_type == BACKING_QCOW2)) ? q->backing : NULL;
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
        case QCOW2_ERR_DATA_FILE:
            return "The external data file is missing or was not allowed";
        case QCOW2_ERR_NOT_FOUND:
            return "No such snapshot";
        default:
            return "Unknown error";
    }
}
