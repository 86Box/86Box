/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 disk image backend: the internal snapshot table (kept,
 *          not changed), reference count checks and repair, and relinking
 *          to another backing file.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#define _GNU_SOURCE
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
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

    q->snapshots = (qcow2_snapshot_t *) qcow2_calloc(q->nb_snapshots, sizeof(qcow2_snapshot_t));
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
        buf      = (uint8_t *) qcow2_calloc(clusters, cs);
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
    uint8_t       *table = (uint8_t *) qcow2_calloc(1, q->cluster_size);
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

    rt    = (uint64_t *) qcow2_calloc(rt_clusters * cs / 8, sizeof(uint64_t));
    block = (uint8_t *) qcow2_calloc(1, cs);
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
