/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 disk image backend: internal snapshots, reference count
 *          checks and repair, persistent dirty bitmaps, and the chain
 *          operations commit and relink.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#define _GNU_SOURCE
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include "minivhd/minivhd.h"
#include "qcow2_internal.h"

#define SNAPSHOT_FIXED  40u
#define SNAPSHOT_EXTRA  24u /* What this backend writes: VM state size, disk size, icount. */
#define MAX_COUNTED     (1ULL << 27)
#define COUNT_SATURATED 0xffffu

/* Snapshot table. */

void
qcow2_snapshots_free(qcow2_t *q)
{
    for (uint32_t i = 0; q->snapshots && (i < q->nb_snapshots); i++) {
        free(q->snapshots[i].id);
        free(q->snapshots[i].name);
        free(q->snapshots[i].extra);
    }
    free(q->snapshots);
    q->snapshots = NULL;
}

static void
snapshot_decode_extra(qcow2_snapshot_t *s)
{
    s->vm_state_size = s->vm_state_size32;
    if (s->extra_size >= 8)
        s->vm_state_size = qcow2_be64(s->extra);
    s->has_disk_size = (s->extra_size >= 16);
    s->disk_size     = s->has_disk_size ? qcow2_be64(s->extra + 8) : 0;
}

int
qcow2_snapshots_load(qcow2_t *q)
{
    uint64_t pos;
    uint8_t  fixed[SNAPSHOT_FIXED];
    int      ret = QCOW2_OK;

    if (!q->nb_snapshots)
        return QCOW2_OK;
    if (q->nb_snapshots > QCOW2_MAX_SNAPSHOTS)
        return QCOW2_ERR_TOO_LARGE;

    q->snapshots = (qcow2_snapshot_t *) calloc(q->nb_snapshots, sizeof(qcow2_snapshot_t));
    if (!q->snapshots)
        return QCOW2_ERR_NO_MEMORY;

    pos = q->snapshots_offset;
    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_snapshots); i++) {
        qcow2_snapshot_t *s = &q->snapshots[i];
        uint16_t          id_len;
        uint16_t          name_len;

        ret = qcow2_file_read(q->fp, pos, fixed, sizeof(fixed));
        if (ret != QCOW2_OK)
            break;
        s->l1_offset       = qcow2_be64(fixed);
        s->l1_size         = qcow2_be32(fixed + 8);
        id_len             = qcow2_be16(fixed + 12);
        name_len           = qcow2_be16(fixed + 14);
        s->date_sec        = qcow2_be32(fixed + 16);
        s->date_nsec       = qcow2_be32(fixed + 20);
        s->vm_clock_nsec   = qcow2_be64(fixed + 24);
        s->vm_state_size32 = qcow2_be32(fixed + 32);
        s->extra_size      = qcow2_be32(fixed + 36);
        pos += sizeof(fixed);

        if ((s->l1_offset & (q->cluster_size - 1)) || (s->l1_offset > QCOW2_MAX_HOST_OFFSET)
            || ((uint64_t) s->l1_size * 8 > QCOW2_MAX_L1_BYTES) || (s->extra_size > 1024)) {
            ret = QCOW2_ERR_CORRUPT;
            break;
        }

        s->extra = (uint8_t *) calloc(1, (size_t) s->extra_size + 1);
        s->id    = (char *) calloc(1, (size_t) id_len + 1);
        s->name  = (char *) calloc(1, (size_t) name_len + 1);
        if (!s->extra || !s->id || !s->name) {
            ret = QCOW2_ERR_NO_MEMORY;
            break;
        }
        ret = qcow2_file_read(q->fp, pos, s->extra, s->extra_size);
        pos += s->extra_size;
        if (ret == QCOW2_OK)
            ret = qcow2_file_read(q->fp, pos, s->id, id_len);
        pos += id_len;
        if (ret == QCOW2_OK)
            ret = qcow2_file_read(q->fp, pos, s->name, name_len);
        pos += name_len;
        pos = (pos + 7) & ~7ULL;
        snapshot_decode_extra(s);

        if (pos - q->snapshots_offset > QCOW2_MAX_SNAPSHOT_TABLE)
            ret = QCOW2_ERR_TOO_LARGE;
    }

    if (ret != QCOW2_OK) {
        qcow2_snapshots_free(q);
        return ret;
    }
    q->snapshots_size = pos - q->snapshots_offset;
    return QCOW2_OK;
}

static uint64_t
snapshot_entry_size(const qcow2_snapshot_t *s)
{
    return (SNAPSHOT_FIXED + s->extra_size + strlen(s->id) + strlen(s->name) + 7) & ~7ULL;
}

/* Writes a snapshot table to new clusters, then points the header at it
   and frees the old table. */
int
qcow2_switch_snapshot_table(qcow2_t *q, qcow2_snapshot_t *snaps, uint32_t count)
{
    const uint64_t cs           = q->cluster_size;
    const uint64_t old_offset   = q->snapshots_offset;
    const uint64_t old_clusters = q->nb_snapshots ? qcow2_div_round_up(q->snapshots_size, cs) : 0;
    uint64_t       size         = 0;
    uint64_t       offset       = 0;
    uint64_t       clusters     = 0;
    uint8_t        hdr[12];
    uint8_t       *buf = NULL;
    int            ret = QCOW2_OK;

    for (uint32_t i = 0; i < count; i++)
        size += snapshot_entry_size(&snaps[i]);
    if (size > QCOW2_MAX_SNAPSHOT_TABLE)
        return QCOW2_ERR_TOO_LARGE;

    if (count) {
        uint64_t pos = 0;

        clusters = qcow2_div_round_up(size, cs);
        buf      = (uint8_t *) calloc((size_t) clusters, (size_t) cs);
        if (!buf)
            return QCOW2_ERR_NO_MEMORY;
        for (uint32_t i = 0; i < count; i++) {
            const qcow2_snapshot_t *s        = &snaps[i];
            const size_t            id_len   = strlen(s->id);
            const size_t            name_len = strlen(s->name);

            qcow2_put_be64(buf + pos, s->l1_offset);
            qcow2_put_be32(buf + pos + 8, s->l1_size);
            qcow2_put_be16(buf + pos + 12, (uint16_t) id_len);
            qcow2_put_be16(buf + pos + 14, (uint16_t) name_len);
            qcow2_put_be32(buf + pos + 16, s->date_sec);
            qcow2_put_be32(buf + pos + 20, s->date_nsec);
            qcow2_put_be64(buf + pos + 24, s->vm_clock_nsec);
            qcow2_put_be32(buf + pos + 32, s->vm_state_size32);
            qcow2_put_be32(buf + pos + 36, s->extra_size);
            memcpy(buf + pos + SNAPSHOT_FIXED, s->extra, s->extra_size);
            memcpy(buf + pos + SNAPSHOT_FIXED + s->extra_size, s->id, id_len);
            memcpy(buf + pos + SNAPSHOT_FIXED + s->extra_size + id_len, s->name, name_len);
            pos += snapshot_entry_size(s);
        }

        ret = qcow2_alloc_clusters(q, clusters, &offset);
        if (ret == QCOW2_OK)
            ret = qcow2_q_write(q, offset, buf, (size_t) (clusters * cs));
        free(buf);
        if (ret == QCOW2_OK)
            ret = qcow2_q_flush(q);
        if (ret == QCOW2_OK)
            ret = qcow2_barrier(q);
        if (ret != QCOW2_OK)
            return ret;
    }

    qcow2_put_be32(hdr, count);
    qcow2_put_be64(hdr + 4, offset);
    ret = qcow2_q_write(q, H_NB_SNAPSHOTS, hdr, sizeof(hdr));
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret != QCOW2_OK)
        return ret;

    q->snapshots_offset = offset;
    q->snapshots_size   = size;
    if (old_clusters)
        ret = qcow2_free_clusters(q, old_offset, old_clusters);
    return ret;
}

/* Gives every snapshot an extra data area that records its disk size, so
   that the image can be resized. Old snapshots had the image's size. */
int
qcow2_snapshots_record_sizes(qcow2_t *q)
{
    int changed = 0;
    int ret;

    for (uint32_t i = 0; i < q->nb_snapshots; i++) {
        qcow2_snapshot_t *s = &q->snapshots[i];

        if (s->has_disk_size)
            continue;
        if (s->extra_size < 16) {
            uint8_t *extra = (uint8_t *) calloc(1, SNAPSHOT_EXTRA);

            if (!extra)
                return QCOW2_ERR_NO_MEMORY;
            qcow2_put_be64(extra, s->vm_state_size);
            qcow2_put_be64(extra + 16, UINT64_MAX);
            free(s->extra);
            s->extra      = extra;
            s->extra_size = SNAPSHOT_EXTRA;
        }
        qcow2_put_be64(s->extra + 8, q->size);
        snapshot_decode_extra(s);
        changed = 1;
    }
    if (!changed)
        return QCOW2_OK;

    ret = qcow2_switch_snapshot_table(q, q->snapshots, q->nb_snapshots);
    return qcow2_check_corrupt(q, ret, "while updating the snapshot table");
}

/* Reference walks. */

/* Adds delta to the reference count of every L2 table an L1 table points
   to and of every host cluster those tables point to. */
static int
walk_tree(qcow2_t *q, const uint64_t *l1, uint32_t l1_size, int delta)
{
    const uint64_t entries = (uint64_t) 1 << q->l2_bits;
    uint8_t       *table   = (uint8_t *) malloc(q->cluster_size);
    int            ret     = QCOW2_OK;

    if (!table)
        return QCOW2_ERR_NO_MEMORY;

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < l1_size); i++) {
        const uint64_t l2_off = l1[i] & L1E_OFFSET_MASK;

        if (!l2_off)
            continue;
        if (l2_off & (q->cluster_size - 1)) {
            ret = QCOW2_ERR_CORRUPT;
            break;
        }

        ret = qcow2_file_read(q->fp, l2_off, table, q->cluster_size);
        if ((ret == QCOW2_OK) && (delta > 0))
            ret = qcow2_update_refcount(q, l2_off, delta);

        for (uint64_t j = 0; (ret == QCOW2_OK) && (j < entries); j++) {
            uint64_t        entry;
            uint64_t        bitmap;
            qcow2_cluster_t c;

            qcow2_l2_read_entry(q, table, j, &entry, &bitmap);
            ret = qcow2_decode(q, entry, bitmap, &c);
            if (ret != QCOW2_OK)
                break;
            if (c.compressed) {
                uint64_t offset;
                uint64_t sectors;
                uint64_t end;

                qcow2_compressed_extent(q, entry, &offset, &sectors);
                offset &= ~511ULL;
                end = offset + sectors * 512u;
                for (uint64_t h = offset & ~((uint64_t) q->cluster_size - 1); (ret == QCOW2_OK) && (h < end); h += q->cluster_size)
                    ret = qcow2_update_refcount(q, h, delta);
            } else if (c.has_host && !q->data_name)
                ret = qcow2_update_refcount(q, c.host, delta);
        }

        if ((ret == QCOW2_OK) && (delta < 0)) {
            qcow2_cache_drop(&q->l2_cache, l2_off);
            ret = qcow2_update_refcount(q, l2_off, delta);
        }
    }

    free(table);
    q->decomp_valid = 0;
    return ret;
}

/* Makes the COPIED flags of the active tables exact: set where the
   reference count is 1, clear elsewhere and on compressed entries. */
static int
fix_copied(qcow2_t *q)
{
    const uint64_t entries = (uint64_t) 1 << q->l2_bits;
    uint8_t       *table;
    uint64_t       refcount;
    int            ret = QCOW2_OK;

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->l1_size); i++) {
        const uint64_t l2_off = q->l1[i] & L1E_OFFSET_MASK;
        uint64_t       l1e;
        int            exclusive;

        if (!l2_off)
            continue;
        ret = qcow2_get_refcount(q, l2_off, &refcount);
        if (ret != QCOW2_OK)
            break;
        exclusive = (refcount == 1);

        ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
        for (uint64_t j = 0; (ret == QCOW2_OK) && (j < entries); j++) {
            uint8_t        *p = table + j * q->l2_entry_bytes;
            uint64_t        entry;
            uint64_t        bitmap;
            uint64_t        fixed;
            qcow2_cluster_t c;

            qcow2_l2_read_entry(q, table, j, &entry, &bitmap);
            ret = qcow2_decode(q, entry, bitmap, &c);
            if (ret != QCOW2_OK)
                break;
            fixed = entry & ~OFLAG_COPIED;
            if (!c.compressed && c.has_host) {
                refcount = 1;
                if (!q->data_name)
                    ret = qcow2_get_refcount(q, c.host, &refcount);
                if ((ret == QCOW2_OK) && exclusive && (refcount == 1))
                    fixed |= OFLAG_COPIED;
                /* Data file clusters are always COPIED. */
                if (q->data_name)
                    fixed |= OFLAG_COPIED;
            }
            if ((ret == QCOW2_OK) && (fixed != entry)) {
                ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
                if (ret != QCOW2_OK)
                    break;
                p = table + j * q->l2_entry_bytes;
                qcow2_put_be64(p, fixed);
                ret = qcow2_q_write(q, l2_off + j * q->l2_entry_bytes, p, 8);
                if (ret != QCOW2_OK)
                    qcow2_cache_drop(&q->l2_cache, l2_off);
            }
            if (ret == QCOW2_OK)
                ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
        }

        l1e = exclusive ? (l2_off | OFLAG_COPIED) : l2_off;
        if ((ret == QCOW2_OK) && (l1e != q->l1[i])) {
            uint8_t field[8];

            q->l1[i] = l1e;
            qcow2_put_be64(field, l1e);
            ret = qcow2_q_write(q, q->l1_offset + (uint64_t) i * 8, field, 8);
        }
    }
    return ret;
}

/* Snapshot operations. */

int
qcow2_snapshot_count(const qcow2_t *q)
{
    return q ? (int) q->nb_snapshots : 0;
}

int
qcow2_snapshot_get(const qcow2_t *q, int index, qcow2_snapshot_info_t *info)
{
    const qcow2_snapshot_t *s;

    if (!q || !info || (index < 0) || ((uint32_t) index >= q->nb_snapshots))
        return QCOW2_ERR_INVALID_PARAM;
    s = &q->snapshots[index];
    memset(info, 0, sizeof(*info));
    snprintf(info->id, sizeof(info->id), "%s", s->id);
    snprintf(info->name, sizeof(info->name), "%s", s->name);
    info->date_sec      = s->date_sec;
    info->date_nsec     = s->date_nsec;
    info->vm_state_size = s->vm_state_size;
    info->disk_size     = s->has_disk_size ? s->disk_size : q->size;
    return QCOW2_OK;
}

static int
find_snapshot(const qcow2_t *q, const char *id_or_name)
{
    for (uint32_t i = 0; i < q->nb_snapshots; i++) {
        if (!strcmp(q->snapshots[i].id, id_or_name))
            return (int) i;
    }
    for (uint32_t i = 0; i < q->nb_snapshots; i++) {
        if (!strcmp(q->snapshots[i].name, id_or_name))
            return (int) i;
    }
    return -1;
}

static int
snapshot_ops_allowed(const qcow2_t *q)
{
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (q->data_name)
        return QCOW2_ERR_UNSUPPORTED; /* The format forbids snapshots with data files. */
    return QCOW2_OK;
}

/* Snapshot operations update reference counts and COPIED flags in
   separate writes. The dirty bit covers them: an interrupted operation
   leaves a dirty image, which the next writable open repairs. Version 2
   images have no dirty bit. */
int
qcow2_set_dirty(qcow2_t *q, int dirty)
{
    uint8_t  field[8];
    uint64_t incompatible;
    int      ret;

    if (q->version < 3)
        return QCOW2_OK;
    incompatible = dirty ? (q->incompatible | INCOMPAT_DIRTY) : (q->incompatible & ~INCOMPAT_DIRTY);
    if (incompatible == q->incompatible)
        return QCOW2_OK;

    ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK) {
        qcow2_put_be64(field, incompatible);
        ret = qcow2_q_write(q, H_INCOMPATIBLE, field, sizeof(field));
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK)
        q->incompatible = incompatible;
    return ret;
}

/* The *_dirty() operations run under the dirty bit and set *changed once
   they start changing the image; until then a failure leaves it as it
   was, and the bit can be cleared again. */
static int
qcow2_snapshot_create_dirty(qcow2_t *q, const char *name, int *changed)
{
    const uint64_t    cs = q ? q->cluster_size : 0;
    qcow2_snapshot_t *snaps;
    qcow2_snapshot_t *s;
    uint64_t          l1_clusters;
    uint64_t          l1_copy;
    uint64_t          next_id = 1;
    uint64_t         *copy;
    char              id[24];
    struct timespec   now;
    int               ret;

    if (!q || !name)
        return QCOW2_ERR_INVALID_PARAM;
    ret = snapshot_ops_allowed(q);
    if (ret != QCOW2_OK)
        return ret;
    if (q->nb_snapshots >= QCOW2_MAX_SNAPSHOTS)
        return QCOW2_ERR_TOO_LARGE;
    if ((strlen(name) > 0xffff) || (find_snapshot(q, name) >= 0))
        return QCOW2_ERR_INVALID_PARAM;
    ret = qcow2_q_flush(q);
    if (ret != QCOW2_OK)
        return ret;

    /* IDs count up from one more than the largest numeric ID, as QEMU's. */
    for (uint32_t i = 0; i < q->nb_snapshots; i++) {
        const uint64_t n = strtoull(q->snapshots[i].id, NULL, 10);

        if (n >= next_id)
            next_id = n + 1;
    }
    snprintf(id, sizeof(id), "%" PRIu64, next_id);

    /* A copy of the active L1 table, then one more reference for
       everything it reaches. */
    l1_clusters = qcow2_div_round_up((uint64_t) q->l1_size * 8, cs);
    copy        = (uint64_t *) malloc(((size_t) q->l1_size + 1) * sizeof(uint64_t));
    if (!copy)
        return QCOW2_ERR_NO_MEMORY;
    for (uint32_t i = 0; i < q->l1_size; i++)
        copy[i] = q->l1[i] & ~OFLAG_COPIED;
    *changed = 1;
    ret      = qcow2_alloc_clusters(q, l1_clusters ? l1_clusters : 1, &l1_copy);
    if (ret == QCOW2_OK)
        ret = qcow2_write_table(q, l1_copy, copy, q->l1_size, l1_clusters ? l1_clusters : 1);
    free(copy);
    if (ret == QCOW2_OK)
        ret = walk_tree(q, q->l1, q->l1_size, 1);
    if (ret == QCOW2_OK)
        ret = fix_copied(q);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret != QCOW2_OK)
        return qcow2_check_corrupt(q, ret, "while taking a snapshot");

    snaps = (qcow2_snapshot_t *) realloc(q->snapshots, ((size_t) q->nb_snapshots + 1) * sizeof(qcow2_snapshot_t));
    if (!snaps)
        return QCOW2_ERR_NO_MEMORY;
    q->snapshots = snaps;
    s            = &snaps[q->nb_snapshots];
    memset(s, 0, sizeof(*s));
    s->l1_offset  = l1_copy;
    s->l1_size    = q->l1_size;
    s->id         = qcow2_strdup(id);
    s->name       = qcow2_strdup(name);
    s->extra      = (uint8_t *) calloc(1, SNAPSHOT_EXTRA);
    s->extra_size = SNAPSHOT_EXTRA;
#ifdef TIME_UTC
    if (timespec_get(&now, TIME_UTC)) {
        s->date_sec  = (uint32_t) now.tv_sec;
        s->date_nsec = (uint32_t) now.tv_nsec;
    }
#else
    /* C runtimes without C11's timespec_get() (MinGW's msvcrt). */
    (void) now;
    s->date_sec = (uint32_t) time(NULL);
#endif
    if (!s->id || !s->name || !s->extra) {
        free(s->id);
        free(s->name);
        free(s->extra);
        return QCOW2_ERR_NO_MEMORY;
    }
    /* No VM state; the disk size; icount -1 for "none". */
    qcow2_put_be64(s->extra + 8, q->size);
    qcow2_put_be64(s->extra + 16, UINT64_MAX);
    snapshot_decode_extra(s);

    ret = qcow2_switch_snapshot_table(q, snaps, q->nb_snapshots + 1);
    if (ret != QCOW2_OK) {
        /* The references taken above leak; the image stays consistent. */
        free(s->id);
        free(s->name);
        free(s->extra);
        return qcow2_check_corrupt(q, ret, "while taking a snapshot");
    }
    q->nb_snapshots++;
    return QCOW2_OK;
}

int
qcow2_snapshot_create(qcow2_t *q, const char *name)
{
    int changed = 0;
    int ret;

    if (!q || !name)
        return QCOW2_ERR_INVALID_PARAM;
    ret = snapshot_ops_allowed(q);
    if (ret != QCOW2_OK)
        return ret;
    ret = qcow2_set_dirty(q, 1);
    if (ret == QCOW2_OK)
        ret = qcow2_snapshot_create_dirty(q, name, &changed);
    /* After a failure the image stays dirty, unless nothing was changed. */
    if ((ret == QCOW2_OK) || !changed)
        (void) qcow2_set_dirty(q, 0);
    return qcow2_check_corrupt(q, ret, "in a snapshot operation");
}

static int
qcow2_snapshot_revert_dirty(qcow2_t *q, const char *id_or_name, int *changed)
{
    const uint64_t    cs = q ? q->cluster_size : 0;
    qcow2_snapshot_t *s;
    uint64_t         *snap_l1 = NULL;
    uint64_t         *old_l1  = NULL;
    uint64_t          new_size;
    uint64_t          need_l1;
    uint64_t          new_l1_size;
    uint64_t          new_clusters;
    uint64_t          new_offset;
    uint64_t          old_offset;
    uint32_t          old_size;
    uint64_t          old_disk_size;
    uint64_t          old_clusters;
    int               index;
    int               ret;

    if (!q || !id_or_name)
        return QCOW2_ERR_INVALID_PARAM;
    ret = snapshot_ops_allowed(q);
    if (ret != QCOW2_OK)
        return ret;
    index = find_snapshot(q, id_or_name);
    if (index < 0)
        return QCOW2_ERR_NOT_FOUND;
    s        = &q->snapshots[index];
    new_size = s->has_disk_size ? s->disk_size : q->size;
    if ((new_size != q->size) && !qcow2_bitmaps_resizable(q))
        return QCOW2_ERR_UNSUPPORTED; /* Bitmaps that are not understood keep their size. */
    need_l1 = qcow2_div_round_up(new_size, 1ULL << (q->cluster_bits + q->l2_bits));
    if (s->l1_size < need_l1)
        return QCOW2_ERR_CORRUPT;

    ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_load_table(q, s->l1_offset, s->l1_size, &snap_l1);
    if (ret != QCOW2_OK)
        return ret;

    /* The snapshot's tree gains the references the active table will hold. */
    *changed = 1;
    ret      = walk_tree(q, snap_l1, s->l1_size, 1);
    if (ret != QCOW2_OK) {
        free(snap_l1);
        return qcow2_check_corrupt(q, ret, "while reverting to a snapshot");
    }

    /* A new active L1 table with the snapshot's entries. */
    new_l1_size  = s->l1_size;
    new_clusters = qcow2_div_round_up(new_l1_size * 8, cs);
    for (uint64_t i = 0; i < new_l1_size; i++)
        snap_l1[i] &= ~OFLAG_COPIED;
    ret = qcow2_alloc_clusters(q, new_clusters ? new_clusters : 1, &new_offset);
    if (ret == QCOW2_OK)
        ret = qcow2_write_table(q, new_offset, snap_l1, new_l1_size, new_clusters ? new_clusters : 1);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK)
        ret = qcow2_write_size_l1(q, new_size, (uint32_t) new_l1_size, new_offset);
    if (ret != QCOW2_OK) {
        free(snap_l1);
        return qcow2_check_corrupt(q, ret, "while reverting to a snapshot");
    }

    old_l1        = q->l1;
    old_size      = q->l1_size;
    old_offset    = q->l1_offset;
    old_clusters  = qcow2_div_round_up((uint64_t) old_size * 8, cs);
    q->l1         = snap_l1;
    q->l1_size    = (uint32_t) new_l1_size;
    q->l1_offset  = new_offset;
    old_disk_size = q->size;
    q->size       = new_size;
    qcow2_cache_clear(&q->l2_cache);
    q->decomp_valid = 0;

    /* The old active tree loses its references; what reaches zero is free. */
    ret = walk_tree(q, old_l1, old_size, -1);
    free(old_l1);
    if (ret == QCOW2_OK)
        ret = qcow2_free_clusters(q, old_offset, old_clusters ? old_clusters : 1);
    if (ret == QCOW2_OK)
        ret = fix_copied(q);
    if (ret == QCOW2_OK)
        ret = qcow2_bitmaps_resize(q, old_disk_size);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    qcow2_bitmaps_mark(q, 0, q->size);
    return qcow2_check_corrupt(q, ret, "while reverting to a snapshot");
}

int
qcow2_snapshot_revert(qcow2_t *q, const char *id_or_name)
{
    int changed = 0;
    int ret;

    if (!q || !id_or_name)
        return QCOW2_ERR_INVALID_PARAM;
    ret = snapshot_ops_allowed(q);
    if (ret != QCOW2_OK)
        return ret;
    ret = qcow2_set_dirty(q, 1);
    if (ret == QCOW2_OK)
        ret = qcow2_snapshot_revert_dirty(q, id_or_name, &changed);
    /* After a failure the image stays dirty, unless nothing was changed. */
    if ((ret == QCOW2_OK) || !changed)
        (void) qcow2_set_dirty(q, 0);
    return qcow2_check_corrupt(q, ret, "in a snapshot operation");
}

static int
qcow2_snapshot_delete_dirty(qcow2_t *q, const char *id_or_name, int *changed)
{
    qcow2_snapshot_t removed;
    uint64_t        *snap_l1 = NULL;
    int              index;
    int              ret;

    if (!q || !id_or_name)
        return QCOW2_ERR_INVALID_PARAM;
    ret = snapshot_ops_allowed(q);
    if (ret != QCOW2_OK)
        return ret;
    index = find_snapshot(q, id_or_name);
    if (index < 0)
        return QCOW2_ERR_NOT_FOUND;
    ret = qcow2_q_flush(q);
    if (ret != QCOW2_OK)
        return ret;

    /* The snapshot leaves the table first; dropping its references after
       that can only leak. */
    removed = q->snapshots[index];
    memmove(&q->snapshots[index], &q->snapshots[index + 1], (q->nb_snapshots - (uint32_t) index - 1) * sizeof(qcow2_snapshot_t));
    *changed = 1;
    ret      = qcow2_switch_snapshot_table(q, q->snapshots, q->nb_snapshots - 1);
    if (ret != QCOW2_OK) {
        memmove(&q->snapshots[index + 1], &q->snapshots[index], (q->nb_snapshots - (uint32_t) index - 1) * sizeof(qcow2_snapshot_t));
        q->snapshots[index] = removed;
        return qcow2_check_corrupt(q, ret, "while deleting a snapshot");
    }
    q->nb_snapshots--;
    if (!q->nb_snapshots) {
        free(q->snapshots);
        q->snapshots = NULL;
    }

    ret = qcow2_load_table(q, removed.l1_offset, removed.l1_size, &snap_l1);
    if (ret == QCOW2_OK)
        ret = walk_tree(q, snap_l1, removed.l1_size, -1);
    free(snap_l1);
    if (ret == QCOW2_OK)
        ret = qcow2_free_clusters(q, removed.l1_offset,
                                  removed.l1_size ? qcow2_div_round_up((uint64_t) removed.l1_size * 8, q->cluster_size) : 1);
    if (ret == QCOW2_OK)
        ret = fix_copied(q);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    free(removed.id);
    free(removed.name);
    free(removed.extra);
    return qcow2_check_corrupt(q, ret, "while deleting a snapshot");
}

int
qcow2_snapshot_delete(qcow2_t *q, const char *id_or_name)
{
    int changed = 0;
    int ret;

    if (!q || !id_or_name)
        return QCOW2_ERR_INVALID_PARAM;
    ret = snapshot_ops_allowed(q);
    if (ret != QCOW2_OK)
        return ret;
    ret = qcow2_set_dirty(q, 1);
    if (ret == QCOW2_OK)
        ret = qcow2_snapshot_delete_dirty(q, id_or_name, &changed);
    /* After a failure the image stays dirty, unless nothing was changed. */
    if ((ret == QCOW2_OK) || !changed)
        (void) qcow2_set_dirty(q, 0);
    return qcow2_check_corrupt(q, ret, "in a snapshot operation");
}

/* Reference counting from scratch. */

typedef struct counts_t {
    uint16_t *count;
    uint64_t  size; /* Entries allocated. */
    uint64_t  used; /* One past the highest cluster referenced. */
    uint64_t  corruptions;
    int       overflow;
} counts_t;

static int
count_add(qcow2_t *q, counts_t *c, uint64_t offset, uint64_t length)
{
    if (!length)
        return QCOW2_OK;
    if (offset + length > QCOW2_MAX_HOST_OFFSET) {
        c->corruptions++;
        return QCOW2_OK;
    }

    for (uint64_t cl = offset >> q->cluster_bits; cl <= ((offset + length - 1) >> q->cluster_bits); cl++) {
        if (cl >= c->size) {
            uint64_t  size = c->size ? c->size : 1024;
            uint16_t *n;

            while (size <= cl)
                size *= 2;
            if (size > MAX_COUNTED)
                return QCOW2_ERR_TOO_LARGE;
            n = (uint16_t *) realloc(c->count, (size_t) size * sizeof(uint16_t));
            if (!n)
                return QCOW2_ERR_NO_MEMORY;
            memset(n + c->size, 0, (size_t) (size - c->size) * sizeof(uint16_t));
            c->count = n;
            c->size  = size;
        }
        if (c->count[cl] == COUNT_SATURATED)
            c->overflow = 1;
        else
            c->count[cl]++;
        if (cl + 1 > c->used)
            c->used = cl + 1;
    }
    return QCOW2_OK;
}

static int
count_tree(qcow2_t *q, counts_t *c, const uint64_t *l1, uint32_t l1_size, uint8_t *table)
{
    const uint64_t entries = (uint64_t) 1 << q->l2_bits;
    int            ret     = QCOW2_OK;

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < l1_size); i++) {
        const uint64_t l2_off = l1[i] & L1E_OFFSET_MASK;

        if (!l2_off)
            continue;
        if ((l2_off & (q->cluster_size - 1)) || (l1[i] & L1E_RESERVED)) {
            c->corruptions++;
            continue;
        }
        ret = count_add(q, c, l2_off, q->cluster_size);
        if (ret == QCOW2_OK)
            ret = qcow2_file_read(q->fp, l2_off, table, q->cluster_size);

        for (uint64_t j = 0; (ret == QCOW2_OK) && (j < entries); j++) {
            uint64_t        entry;
            uint64_t        bitmap;
            qcow2_cluster_t cl;

            qcow2_l2_read_entry(q, table, j, &entry, &bitmap);
            if (qcow2_decode(q, entry, bitmap, &cl) != QCOW2_OK) {
                c->corruptions++;
                continue;
            }
            if (cl.compressed) {
                uint64_t offset;
                uint64_t sectors;

                qcow2_compressed_extent(q, entry, &offset, &sectors);
                offset &= ~511ULL;
                if (offset < q->cluster_size)
                    c->corruptions++;
                else
                    ret = count_add(q, c, offset, sectors * 512u);
            } else if (cl.has_host && !q->data_name)
                ret = count_add(q, c, cl.host, q->cluster_size);
        }
    }
    return ret;
}

/* Counts the references to every host cluster. With refcounts, the
   refcount table and blocks are counted too. */
static int
count_references(qcow2_t *q, counts_t *c, int refcounts)
{
    const uint64_t cs    = q->cluster_size;
    uint8_t       *table = (uint8_t *) malloc(q->cluster_size);
    int            ret;

    if (!table)
        return QCOW2_ERR_NO_MEMORY;
    memset(c, 0, sizeof(*c));

    ret = count_add(q, c, 0, cs);
    if (ret == QCOW2_OK)
        ret = count_add(q, c, q->l1_offset, (uint64_t) q->l1_size * 8);
    if (ret == QCOW2_OK)
        ret = count_tree(q, c, q->l1, q->l1_size, table);

    if ((ret == QCOW2_OK) && q->nb_snapshots)
        ret = count_add(q, c, q->snapshots_offset, q->snapshots_size);
    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_snapshots); i++) {
        const qcow2_snapshot_t *s = &q->snapshots[i];
        uint64_t               *l1;

        ret = count_add(q, c, s->l1_offset, (uint64_t) s->l1_size * 8);
        if (ret == QCOW2_OK)
            ret = qcow2_load_table(q, s->l1_offset, s->l1_size, &l1);
        if (ret == QCOW2_OK) {
            ret = count_tree(q, c, l1, s->l1_size, table);
            free(l1);
        }
    }

    if ((ret == QCOW2_OK) && refcounts) {
        ret = count_add(q, c, q->rt_offset, (uint64_t) q->rt_clusters * cs);
        for (uint64_t i = 0; (ret == QCOW2_OK) && (i < q->rt_entries); i++) {
            const uint64_t rb = q->rt[i] & REFT_OFFSET_MASK;

            if (!rb)
                continue;
            if (rb & (cs - 1))
                c->corruptions++;
            else
                ret = count_add(q, c, rb, cs);
        }
    }

    if ((ret == QCOW2_OK) && q->has_bitmaps_ext) {
        if (!q->bitmaps && q->nb_bitmaps)
            ret = QCOW2_ERR_UNSUPPORTED; /* The directory could not be read. */
        else
            ret = count_add(q, c, q->bitmap_dir_offset, q->bitmap_dir_size);
        for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_bitmaps); i++) {
            const qcow2_bitmap_t *b  = &q->bitmaps[i];
            uint64_t             *bt = NULL;

            ret = count_add(q, c, b->table_offset, (uint64_t) b->table_size * 8);
            if (ret == QCOW2_OK)
                ret = qcow2_load_table(q, b->table_offset, b->table_size, &bt);
            for (uint32_t j = 0; (ret == QCOW2_OK) && (j < b->table_size); j++) {
                const uint64_t off = bt[j] & L1E_OFFSET_MASK;

                if (off)
                    ret = count_add(q, c, off, cs);
            }
            free(bt);
        }
    }

    free(table);
    if (ret != QCOW2_OK) {
        free(c->count);
        c->count = NULL;
    }
    return ret;
}

/* Compares stored and computed reference counts, and the COPIED flags of
   the active tables. */
static int
compare_counts(qcow2_t *q, const counts_t *c, qcow2_check_result_t *r)
{
    uint64_t stored;
    int      ret = QCOW2_OK;

    memset(r, 0, sizeof(*r));
    r->corruptions = c->corruptions + (c->overflow ? 1 : 0);
    for (uint64_t cl = 0; cl < c->used; cl++) {
        ret = qcow2_get_refcount(q, cl << q->cluster_bits, &stored);
        if (ret != QCOW2_OK)
            return ret;
        if (stored < c->count[cl]) {
            qcow2_log("QCOW2: cluster %" PRIu64 ": refcount %" PRIu64 ", %u references\n", cl, stored, c->count[cl]);
            r->corruptions++;
        } else if (stored > c->count[cl])
            r->leaks++;
    }

    /* Past the last reference, every count that is not 0 is a leak. */
    for (uint64_t i = c->used >> q->rb_bits; i < q->rt_entries; i++) {
        const uint64_t rb_off = q->rt[i] & REFT_OFFSET_MASK;
        uint8_t       *rb;

        if (!rb_off || (rb_off & (q->cluster_size - 1)))
            continue;
        ret = qcow2_cache_get(q, &q->rb_cache, rb_off, &rb);
        if (ret != QCOW2_OK)
            return ret;
        for (uint64_t j = 0; j < (1ULL << q->rb_bits); j++) {
            if (((i << q->rb_bits) + j >= c->used) && qcow2_rb_get(q, rb, j))
                r->leaks++;
        }
    }
    r->clusters = c->used;

    /* COPIED must be exact in the active tables. */
    for (uint32_t i = 0; i < q->l1_size; i++) {
        const uint64_t l2_off  = q->l1[i] & L1E_OFFSET_MASK;
        const uint64_t entries = (uint64_t) 1 << q->l2_bits;
        uint8_t       *table;
        uint64_t       refcount;

        if (!l2_off || (l2_off & (q->cluster_size - 1)))
            continue;
        ret = qcow2_get_refcount(q, l2_off, &refcount);
        if (ret != QCOW2_OK)
            return ret;
        if ((refcount == 1) != !!(q->l1[i] & OFLAG_COPIED)) {
            qcow2_log("QCOW2: L1 entry %u: COPIED does not match refcount %" PRIu64 "\n", i, refcount);
            r->corruptions++;
        }

        for (uint64_t j = 0; j < entries; j++) {
            uint64_t        entry;
            uint64_t        bitmap;
            qcow2_cluster_t cl;

            ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
            if (ret != QCOW2_OK)
                return ret;
            qcow2_l2_read_entry(q, table, j, &entry, &bitmap);
            if ((qcow2_decode(q, entry, bitmap, &cl) != QCOW2_OK) || cl.compressed || !cl.has_host || q->data_name)
                continue;
            ret = qcow2_get_refcount(q, cl.host, &refcount);
            if (ret != QCOW2_OK)
                return ret;
            if ((refcount == 1) != cl.copied) {
                qcow2_log("QCOW2: L2 entry %u/%" PRIu64 ": COPIED does not match refcount %" PRIu64 "\n", i, j, refcount);
                r->corruptions++;
            }
        }
    }
    return QCOW2_OK;
}

/* Writes a fresh refcount structure for the computed counts at the end of
   the file and switches the header to it. */
static int
rebuild_refcounts(qcow2_t *q, counts_t *c)
{
    const uint64_t cs         = q->cluster_size;
    const uint64_t rb_entries = 1ULL << q->rb_bits;
    int64_t        length     = qcow2_file_length(q->fp);
    uint64_t       start;
    uint64_t       rb_count    = 0;
    uint64_t       rt_clusters = 1;
    uint64_t      *rt;
    uint8_t       *block;
    uint8_t        hdr[12];
    int            ret = QCOW2_OK;

    if (length < 0)
        return QCOW2_ERR_IO;
    if (c->overflow)
        return QCOW2_ERR_TOO_LARGE;
    /* What counts as free is decided anew. */
    qcow2_forget_freed(q);
    for (uint64_t i = 0; i < c->used; i++) {
        if (c->count[i] > q->refcount_max)
            return QCOW2_ERR_TOO_LARGE;
    }

    start = (((uint64_t) length + cs - 1) >> q->cluster_bits);
    if (start < c->used)
        start = c->used;

    /* The table and the blocks follow each other from start; they must
       cover themselves. */
    for (;;) {
        const uint64_t end     = start + rt_clusters + rb_count;
        const uint64_t need_rb = qcow2_div_round_up(end, rb_entries);
        const uint64_t need_rt = qcow2_div_round_up(need_rb * 8, cs);

        if ((need_rb == rb_count) && (need_rt == rt_clusters))
            break;
        rb_count    = need_rb;
        rt_clusters = need_rt ? need_rt : 1;
    }
    if (rt_clusters * cs > QCOW2_MAX_REFTABLE_BYTES)
        return QCOW2_ERR_TOO_LARGE;

    for (uint64_t i = 0; (ret == QCOW2_OK) && (i < rt_clusters + rb_count); i++)
        ret = count_add(q, c, (start + i) * cs, cs);
    if (ret != QCOW2_OK)
        return ret;

    rt    = (uint64_t *) calloc((size_t) (rt_clusters * cs / 8), sizeof(uint64_t));
    block = (uint8_t *) malloc((size_t) cs);
    if (!rt || !block) {
        free(rt);
        free(block);
        return QCOW2_ERR_NO_MEMORY;
    }

    /* Blocks first, then the table, then the header. */
    for (uint64_t b = 0; (ret == QCOW2_OK) && (b < rb_count); b++) {
        const uint64_t at = (start + rt_clusters + b) * cs;

        memset(block, 0, (size_t) cs);
        for (uint64_t i = 0; i < rb_entries; i++) {
            const uint64_t cl = b * rb_entries + i;

            if (cl < c->size)
                qcow2_rb_set(q, block, i, c->count[cl]);
        }
        rt[b] = at;
        ret   = qcow2_q_write(q, at, block, (size_t) cs);
    }
    free(block);
    if (ret == QCOW2_OK)
        ret = qcow2_write_table(q, start * cs, rt, rb_count, rt_clusters);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret == QCOW2_OK) {
        qcow2_put_be64(hdr, start * cs);
        qcow2_put_be32(hdr + 8, (uint32_t) rt_clusters);
        ret = qcow2_q_write(q, H_RT_OFFSET, hdr, sizeof(hdr));
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret != QCOW2_OK) {
        free(rt);
        return ret;
    }

    free(q->rt);
    q->rt          = rt;
    q->rt_offset   = start * cs;
    q->rt_clusters = (uint32_t) rt_clusters;
    q->rt_entries  = rt_clusters * cs / 8;
    qcow2_cache_clear(&q->rb_cache);
    q->free_hint = cs;
    qcow2_log("QCOW2: %s: reference counts rebuilt\n", q->path);
    return QCOW2_OK;
}

int
qcow2_check(qcow2_t *q, int repair, qcow2_check_result_t *result)
{
    qcow2_check_result_t r;
    counts_t             c;
    int                  ret;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (repair && q->read_only)
        return QCOW2_ERR_READ_ONLY;
    (void) qcow2_q_flush(q);

    ret = count_references(q, &c, 1);
    if (ret == QCOW2_OK)
        ret = compare_counts(q, &c, &r);
    free(c.count);
    if (ret != QCOW2_OK)
        return ret;

    if (repair && (r.corruptions || r.leaks)) {
        ret = count_references(q, &c, 0);
        if (ret == QCOW2_OK) {
            if (c.corruptions)
                ret = QCOW2_ERR_CORRUPT; /* Bad pointers cannot be repaired here. */
            else
                ret = rebuild_refcounts(q, &c);
        }
        free(c.count);
        if (ret == QCOW2_OK)
            ret = fix_copied(q);
        if (ret == QCOW2_OK) {
            ret = count_references(q, &c, 1);
            if (ret == QCOW2_OK)
                ret = compare_counts(q, &c, &r);
            free(c.count);
        }
        if (ret != QCOW2_OK)
            return ret;
    }

    if (result)
        *result = r;
    return QCOW2_OK;
}

/* Called on a writable open of an image with the dirty bit. */
int
qcow2_rebuild_if_dirty(qcow2_t *q)
{
    qcow2_check_result_t r;
    uint8_t              field[8];
    int                  ret;

    if (!(q->incompatible & INCOMPAT_DIRTY))
        return QCOW2_OK;

    pclog("QCOW2: %s: image has stale reference counts; repairing\n", q->path);
    ret = qcow2_check(q, 1, &r);
    if ((ret == QCOW2_OK) && (r.corruptions || r.leaks))
        ret = QCOW2_ERR_CORRUPT;
    if (ret != QCOW2_OK) {
        pclog("QCOW2: %s: repair failed: %s\n", q->path, qcow2_strerror(ret));
        return ret;
    }

    q->incompatible &= ~INCOMPAT_DIRTY;
    qcow2_put_be64(field, q->incompatible);
    ret = qcow2_q_write(q, H_INCOMPATIBLE, field, sizeof(field));
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret != QCOW2_OK)
        q->incompatible |= INCOMPAT_DIRTY;
    return ret;
}

/* Commit. */

typedef struct commit_target_t {
    int       type;
    qcow2_t  *q;
    FILE     *fp;
    MVHDMeta *vhd;
    uint64_t  size;
} commit_target_t;

static int
target_write(commit_target_t *t, uint64_t offset, const uint8_t *data, size_t length)
{
    switch (t->type) {
        case BACKING_QCOW2:
            return qcow2_write(t->q, offset, data, length);
        case BACKING_VHD:
            /* Commit works on whole sectors. */
            if ((offset & 511u) || (length & 511u))
                return QCOW2_ERR_INVALID_PARAM;
            return (mvhd_write_sectors(t->vhd, (uint32_t) (offset >> 9), (int) (length >> 9), (void *) data) == 0)
                ? QCOW2_OK
                : QCOW2_ERR_IO;
        default:
            return qcow2_file_write(t->fp, offset, data, length);
    }
}

int
qcow2_commit(qcow2_t *q)
{
    const uint64_t       cs = q ? q->cluster_size : 0;
    commit_target_t      t;
    qcow2_open_options_t options;
    uint8_t             *buf = NULL;
    uint64_t            *old_l1;
    int                  error = QCOW2_OK;
    int                  ret   = QCOW2_OK;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (q->backing_missing)
        return QCOW2_ERR_BACKING;
    if (q->backing_type == BACKING_NONE)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->data_raw)
        return QCOW2_ERR_UNSUPPORTED;

    memset(&t, 0, sizeof(t));
    t.type = q->backing_type;
    switch (t.type) {
        case BACKING_QCOW2:
            options           = q->options;
            options.read_only = 0;
            t.q               = qcow2_open_ex(q->backing_path, &options, &error);
            if (!t.q)
                return (error == QCOW2_ERR_NO_MEMORY) ? error : QCOW2_ERR_BACKING;
            if (t.q->size < q->size)
                ret = qcow2_grow(t.q, q->size);
            break;
        case BACKING_VHD:
            t.vhd = mvhd_open(q->backing_path, false, &error);
            if (!t.vhd)
                return QCOW2_ERR_BACKING;
            if (mvhd_get_current_size(t.vhd) < q->size)
                ret = QCOW2_ERR_TOO_LARGE; /* VHDs are not resized here. */
            break;
        default:
            t.fp = plat_fopen(q->backing_path, "rb+");
            if (!t.fp)
                return QCOW2_ERR_BACKING;
            break;
    }

    buf = (uint8_t *) malloc((size_t) cs);
    if (!buf)
        ret = QCOW2_ERR_NO_MEMORY;

    /* Everything the image maps goes down, whole subclusters at a time. */
    for (uint64_t offset = 0; (ret == QCOW2_OK) && (offset < q->size); offset += cs) {
        const uint64_t  idx = offset >> (q->cluster_bits + q->l2_bits);
        const uint64_t  len = ((q->size - offset) < cs) ? (q->size - offset) : cs;
        qcow2_cluster_t c;
        uint64_t        entry;
        uint64_t        bitmap;
        uint8_t        *table;
        uint64_t        l2_off;
        uint32_t        mapped;

        if ((idx >= q->l1_size) || !(q->l1[idx] & L1E_OFFSET_MASK)) {
            offset |= (1ULL << (q->cluster_bits + q->l2_bits)) - 1;
            offset -= cs - 1;
            continue;
        }
        l2_off = q->l1[idx] & L1E_OFFSET_MASK;
        ret    = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
        if (ret != QCOW2_OK)
            break;
        qcow2_l2_read_entry(q, table, (offset >> q->cluster_bits) & ((1ULL << q->l2_bits) - 1), &entry, &bitmap);
        ret = qcow2_decode(q, entry, bitmap, &c);
        if (ret != QCOW2_OK)
            break;
        mapped = c.compressed ? q->sc_full : (c.alloc | c.zero);
        if (!mapped)
            continue;

        ret = qcow2_read_raw(q, offset, buf, (size_t) len);
        for (uint32_t s = 0; (ret == QCOW2_OK) && (s < 32); s++) {
            const uint64_t from = (uint64_t) s << q->sc_bits;
            uint64_t       to   = (uint64_t) (s + 1) << q->sc_bits;

            if (!(mapped & (1u << s)) || (from >= len))
                continue;
            if (to > len)
                to = len;
            ret = target_write(&t, offset + from, buf + from, (size_t) (to - from));
        }
    }
    free(buf);

    /* The data is safe in the backing image before the image is emptied. */
    if (t.q) {
        if (ret == QCOW2_OK)
            ret = qcow2_sync(t.q);
        qcow2_close(t.q);
    } else if (t.vhd)
        mvhd_close(t.vhd);
    else if (t.fp) {
        if (ret == QCOW2_OK)
            ret = qcow2_file_sync(t.fp);
        fclose(t.fp);
    }
    if (ret != QCOW2_OK)
        return ret;

    /* Empty the image: a zeroed active L1 table first, then the references
       of what it reached. Snapshots keep their own. */
    old_l1 = (uint64_t *) malloc(((size_t) q->l1_size + 1) * sizeof(uint64_t));
    if (!old_l1)
        return QCOW2_ERR_NO_MEMORY;
    memcpy(old_l1, q->l1, (size_t) q->l1_size * sizeof(uint64_t));
    memset(q->l1, 0, (size_t) q->l1_size * sizeof(uint64_t));
    ret = qcow2_write_l1(q);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = walk_tree(q, old_l1, q->l1_size, -1);
    free(old_l1);
    qcow2_cache_clear(&q->l2_cache);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret != QCOW2_OK)
        return qcow2_check_corrupt(q, ret, "while committing");

    /* Reopen the backing image to drop what it cached. */
    {
        char *name   = qcow2_strdup(q->backing_name);
        char *format = q->backing_format ? qcow2_strdup(q->backing_format) : NULL;

        qcow2_close_backing(q);
        ret = (name) ? qcow2_open_backing(q, name, format, 0) : QCOW2_ERR_NO_MEMORY;
        free(name);
        free(format);
    }
    return ret;
}

/* Relink. */

int
qcow2_set_backing(qcow2_t *q, const char *name, const char *format)
{
    qcow2_t saved;
    int     ret = QCOW2_OK;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (name && name[0] && (strlen(name) > QCOW2_MAX_BACKING_NAME))
        return QCOW2_ERR_TOO_LARGE;
    if (name && name[0] && q->data_raw)
        return QCOW2_ERR_UNSUPPORTED;

    /* Open the new backing file next to the old one, then switch. */
    memcpy(&saved, q, sizeof(saved));
    q->backing_name    = NULL;
    q->backing_path    = NULL;
    q->backing_format  = NULL;
    q->backing         = NULL;
    q->backing_fp      = NULL;
    q->backing_vhd     = NULL;
    q->backing_type    = BACKING_NONE;
    q->backing_size    = 0;
    q->backing_missing = 0;

    if (name && name[0])
        ret = qcow2_open_backing(q, name, format, 0);
    if (ret == QCOW2_OK)
        ret = qcow2_write_header_extensions(q, (name && name[0]) ? name : NULL, (name && name[0]) ? q->backing_format : NULL);

    if (ret != QCOW2_OK) {
        qcow2_close_backing(q);
        q->backing_name    = saved.backing_name;
        q->backing_path    = saved.backing_path;
        q->backing_format  = saved.backing_format;
        q->backing         = saved.backing;
        q->backing_fp      = saved.backing_fp;
        q->backing_vhd     = saved.backing_vhd;
        q->backing_type    = saved.backing_type;
        q->backing_size    = saved.backing_size;
        q->backing_missing = saved.backing_missing;
        return ret;
    }

    {
        qcow2_t old;

        memset(&old, 0, sizeof(old));
        old.backing_name   = saved.backing_name;
        old.backing_path   = saved.backing_path;
        old.backing_format = saved.backing_format;
        old.backing        = saved.backing;
        old.backing_fp     = saved.backing_fp;
        old.backing_vhd    = saved.backing_vhd;
        qcow2_close_backing(&old);
    }
    return QCOW2_OK;
}
