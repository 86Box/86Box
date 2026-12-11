/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 disk image backend: compaction.
 *
 *          Three passes, all invisible to the guest:
 *
 *          1. Clusters (or subclusters) that hold only zeroes lose their
 *             host clusters, as do zero clusters that kept one.
 *          2. Optionally, clusters are stored compressed where that saves
 *             at least a sector.
 *          3. The cluster at the end of the file is moved into the lowest
 *             free cluster, again and again, until no free cluster is left
 *             below the end or the last cluster cannot move; then the file
 *             is truncated. Data clusters (also those shared with
 *             snapshots), L2 tables, refcount blocks, the refcount table,
 *             L1 tables, the snapshot table and bitmaps move; compressed
 *             extents, the header and the LUKS header stay.
 *
 *          Only clusters with a single owner are changed in passes 1 and
 *          2, so that nothing is copied out of a snapshot. Every move
 *          writes the copy, then the references, then frees the original,
 *          and the whole compaction runs under the dirty bit: an
 *          interruption leaves an image that the next writable open
 *          repairs.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include "qcow2_internal.h"

enum {
    K_FREE = 0,
    K_FIXED, /* Cannot move: header, compressed extents, LUKS header, unknown. */
    K_DATA,
    K_L2,
    K_L1, /* The active L1 table. */
    K_SNAP_L1,
    K_RT,
    K_RB,
    K_SNAPTAB,
    K_BITMAP
};

typedef struct ref_t {
    uint32_t table; /* DATA: L2 table id; L2: L1 table (0 active, 1 + snapshot). */
    uint32_t index; /* Entry in that table. */
    uint32_t next;  /* 1 + next reference; 0 ends the list. */
} ref_t;

/* What every host cluster is and who points at it. */
typedef struct map_t {
    uint64_t  n;
    uint8_t  *kind;
    uint32_t *head; /* 1 + first reference (DATA, L2). */
    uint32_t *aux;  /* L2: table id; RB: refcount table index; SNAP_L1: snapshot. */
    ref_t    *refs;
    uint32_t  nrefs;
    uint32_t  cap;
    uint64_t *l2_off; /* By L2 table id. */
    uint32_t  nl2;
    uint32_t  capl2;
} map_t;

static void
map_free(map_t *m)
{
    free(m->kind);
    free(m->head);
    free(m->aux);
    free(m->refs);
    free(m->l2_off);
    memset(m, 0, sizeof(*m));
}

static int
add_ref(map_t *m, uint64_t cl, uint32_t table, uint32_t index)
{
    if (m->nrefs == m->cap) {
        const uint32_t cap  = m->cap ? m->cap * 2 : 4096;
        ref_t         *refs = (ref_t *) realloc(m->refs, (size_t) cap * sizeof(ref_t));

        if (!refs || (cap < m->cap))
            return QCOW2_ERR_NO_MEMORY;
        m->refs = refs;
        m->cap  = cap;
    }
    m->refs[m->nrefs].table = table;
    m->refs[m->nrefs].index = index;
    m->refs[m->nrefs].next  = m->head[cl];
    m->head[cl]             = ++m->nrefs;
    return QCOW2_OK;
}

/* A cluster claimed twice, by different kinds, is left where it is. */
static void
mark(const qcow2_t *q, map_t *m, uint64_t offset, uint64_t length, uint8_t kind, uint32_t aux)
{
    if (!length)
        return;
    for (uint64_t cl = offset >> q->cluster_bits; cl <= ((offset + length - 1) >> q->cluster_bits); cl++) {
        if (cl >= m->n)
            continue;
        if (m->kind[cl] == K_FREE) {
            m->kind[cl] = kind;
            m->aux[cl]  = aux;
        } else if ((m->kind[cl] != kind) || (m->aux[cl] != aux))
            m->kind[cl] = K_FIXED;
    }
}

static int
refcount_of(qcow2_t *q, uint64_t cl, uint64_t *refcount)
{
    return qcow2_get_refcount(q, cl << q->cluster_bits, refcount);
}

/* One past the highest cluster in use. */
static int
used_top(qcow2_t *q, uint64_t from, uint64_t *top)
{
    uint64_t refcount = 0;
    int      ret      = QCOW2_OK;

    while (from > 1) {
        const uint64_t idx = (from - 1) >> q->rb_bits;

        /* A refcount block that does not exist counts nothing. */
        if ((idx >= q->rt_entries) || !(q->rt[idx] & REFT_OFFSET_MASK)) {
            from = idx << q->rb_bits;
            continue;
        }
        ret = refcount_of(q, from - 1, &refcount);
        if ((ret != QCOW2_OK) || refcount)
            break;
        from--;
    }
    if (from < 1)
        from = 1;
    *top = from;
    return ret;
}

static int
lowest_free(qcow2_t *q, uint64_t limit, uint64_t *cluster)
{
    uint64_t refcount;
    int      ret;

    for (uint64_t cl = q->free_hint >> q->cluster_bits; cl < limit; cl++) {
        ret = refcount_of(q, cl, &refcount);
        if (ret != QCOW2_OK)
            return ret;
        if (!refcount) {
            *cluster = cl;
            return QCOW2_OK;
        }
    }
    *cluster = limit;
    return QCOW2_OK;
}

static int
map_tree(qcow2_t *q, map_t *m, const uint64_t *l1, uint32_t l1_size, uint32_t table, uint8_t *buf)
{
    const uint64_t entries = (uint64_t) 1 << q->l2_bits;
    int            ret     = QCOW2_OK;

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < l1_size); i++) {
        const uint64_t off = l1[i] & L1E_OFFSET_MASK;
        const uint64_t cl  = off >> q->cluster_bits;

        if (!off)
            continue;
        if (cl >= m->n)
            return QCOW2_ERR_CORRUPT;

        if (m->kind[cl] == K_FREE) {
            if (m->nl2 == m->capl2) {
                const uint32_t cap = m->capl2 ? m->capl2 * 2 : 256;
                uint64_t      *l2  = (uint64_t *) realloc(m->l2_off, (size_t) cap * sizeof(uint64_t));

                if (!l2)
                    return QCOW2_ERR_NO_MEMORY;
                m->l2_off = l2;
                m->capl2  = cap;
            }
            m->kind[cl]       = K_L2;
            m->aux[cl]        = m->nl2;
            m->l2_off[m->nl2] = off;

            ret = qcow2_file_read(q->fp, off, buf, q->cluster_size);
            for (uint64_t j = 0; (ret == QCOW2_OK) && (j < entries); j++) {
                uint64_t        entry;
                uint64_t        bitmap;
                qcow2_cluster_t c;

                qcow2_l2_read_entry(q, buf, j, &entry, &bitmap);
                ret = qcow2_decode(q, entry, bitmap, &c);
                if (ret != QCOW2_OK)
                    break;
                if (c.compressed) {
                    uint64_t extent;
                    uint64_t sectors;

                    qcow2_compressed_extent(q, entry, &extent, &sectors);
                    extent &= ~511ULL;
                    mark(q, m, extent, sectors * 512u, K_FIXED, 0);
                } else if (c.has_host && !q->data_name) {
                    const uint64_t hc = c.host >> q->cluster_bits;

                    if (hc >= m->n)
                        return QCOW2_ERR_CORRUPT;
                    if (m->kind[hc] == K_FREE)
                        m->kind[hc] = K_DATA;
                    if (m->kind[hc] == K_DATA)
                        ret = add_ref(m, hc, m->nl2, (uint32_t) j);
                    else
                        m->kind[hc] = K_FIXED;
                }
            }
            m->nl2++;
        } else if (m->kind[cl] != K_L2)
            m->kind[cl] = K_FIXED;

        if ((ret == QCOW2_OK) && (m->kind[cl] == K_L2))
            ret = add_ref(m, cl, table, i);
    }
    return ret;
}

static int
map_build(qcow2_t *q, map_t *m, uint64_t top)
{
    const uint64_t cs  = q->cluster_size;
    uint8_t       *buf = (uint8_t *) malloc((size_t) cs);
    int            ret = QCOW2_OK;

    memset(m, 0, sizeof(*m));
    m->n    = top + 1;
    m->kind = (uint8_t *) calloc((size_t) m->n, 1);
    m->head = (uint32_t *) calloc((size_t) m->n, sizeof(uint32_t));
    m->aux  = (uint32_t *) calloc((size_t) m->n, sizeof(uint32_t));
    if (!buf || !m->kind || !m->head || !m->aux) {
        free(buf);
        map_free(m);
        return QCOW2_ERR_NO_MEMORY;
    }

    mark(q, m, 0, cs, K_FIXED, 0);
    mark(q, m, q->l1_offset, (uint64_t) q->l1_size * 8, K_L1, 0);
    mark(q, m, q->rt_offset, (uint64_t) q->rt_clusters * cs, K_RT, 0);
    for (uint64_t i = 0; i < q->rt_entries; i++) {
        const uint64_t rb = q->rt[i] & REFT_OFFSET_MASK;

        if (rb)
            mark(q, m, rb, cs, K_RB, (uint32_t) i);
    }
    if (q->nb_snapshots)
        mark(q, m, q->snapshots_offset, q->snapshots_size, K_SNAPTAB, 0);
    for (uint32_t s = 0; s < q->nb_snapshots; s++)
        mark(q, m, q->snapshots[s].l1_offset, (uint64_t) q->snapshots[s].l1_size * 8, K_SNAP_L1, s);

    /* Bitmaps move all together, by being written anew. */
    if (q->has_bitmaps_ext && q->bitmaps) {
        const uint8_t kind = qcow2_bitmaps_resizable(q) ? K_BITMAP : K_FIXED;

        mark(q, m, q->bitmap_dir_offset, q->bitmap_dir_size, kind, 0);
        for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_bitmaps); i++) {
            const qcow2_bitmap_t *b     = &q->bitmaps[i];
            uint64_t             *table = NULL;

            mark(q, m, b->table_offset, (uint64_t) b->table_size * 8, kind, 0);
            ret = qcow2_load_table(q, b->table_offset, b->table_size, &table);
            for (uint32_t j = 0; (ret == QCOW2_OK) && (j < b->table_size); j++) {
                if (table[j] & L1E_OFFSET_MASK)
                    mark(q, m, table[j] & L1E_OFFSET_MASK, cs, kind, 0);
            }
            free(table);
        }
    }
    if (q->crypt_method == CRYPT_LUKS)
        mark(q, m, q->crypt_offset, q->crypt_length, K_FIXED, 0);

    if (ret == QCOW2_OK)
        ret = map_tree(q, m, q->l1, q->l1_size, 0, buf);
    for (uint32_t s = 0; (ret == QCOW2_OK) && (s < q->nb_snapshots); s++) {
        uint64_t *l1 = NULL;

        ret = qcow2_load_table(q, q->snapshots[s].l1_offset, q->snapshots[s].l1_size, &l1);
        if (ret == QCOW2_OK)
            ret = map_tree(q, m, l1, q->snapshots[s].l1_size, 1 + s, buf);
        free(l1);
    }

    free(buf);
    if (ret != QCOW2_OK)
        map_free(m);
    return ret;
}

/* Moves one cluster: a copy at the lowest free cluster with the same
   reference count, then the references, then the original is freed. */
static int
move_cluster(qcow2_t *q, map_t *m, uint64_t cl, uint8_t *buf, uint64_t *moved_to)
{
    const uint64_t cs   = q->cluster_size;
    const uint64_t from = cl << q->cluster_bits;
    const uint8_t  kind = m->kind[cl];
    uint64_t       to;
    uint64_t       refcount;
    int            ret;

    ret = refcount_of(q, cl, &refcount);
    if ((ret == QCOW2_OK) && (!refcount || (refcount > INT32_MAX)))
        ret = QCOW2_ERR_CORRUPT;
    if (ret == QCOW2_OK)
        ret = qcow2_alloc_clusters(q, 1, &to);
    if (ret != QCOW2_OK)
        return ret;
    if ((to >> q->cluster_bits) >= cl) {
        /* Nothing free below it after all. */
        *moved_to = 0;
        return qcow2_update_refcount(q, to, -1);
    }
    if (refcount > 1)
        ret = qcow2_update_refcount(q, to, (int) (refcount - 1));

    /* The copy. LUKS encrypts with the host sector as IV, so encrypted
       data is decrypted and encrypted again at its new place. */
    if ((ret == QCOW2_OK) && (kind == K_DATA) && (q->crypt_method == CRYPT_LUKS)) {
        const ref_t   *r      = &m->refs[m->head[cl] - 1];
        const uint64_t l2_cl  = m->l2_off[r->table] >> q->cluster_bits;
        const uint32_t l1_idx = m->refs[m->head[l2_cl] - 1].index;
        const uint64_t guest  = ((uint64_t) l1_idx << (q->cluster_bits + q->l2_bits)) + ((uint64_t) r->index << q->cluster_bits);

        ret = qcow2_data_read(q, from, guest, buf, (size_t) cs);
        if (ret == QCOW2_OK)
            ret = qcow2_data_write(q, to, guest, buf, (size_t) cs);
    } else if (ret == QCOW2_OK) {
        uint8_t *cached = NULL;

        if (kind == K_RB)
            ret = qcow2_cache_get(q, &q->rb_cache, from, &cached);
        else if (kind == K_L2)
            ret = qcow2_cache_get(q, &q->l2_cache, from, &cached);
        else
            ret = qcow2_file_read(q->fp, from, buf, (size_t) cs);
        if (ret == QCOW2_OK)
            ret = qcow2_q_write(q, to, cached ? cached : buf, (size_t) cs);
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);

    /* The references. */
    if ((ret == QCOW2_OK) && (kind == K_DATA)) {
        for (uint32_t r = m->head[cl]; (ret == QCOW2_OK) && r; r = m->refs[r - 1].next) {
            const uint64_t l2_off = m->l2_off[m->refs[r - 1].table];
            const uint32_t idx    = m->refs[r - 1].index;
            uint64_t       entry;
            uint64_t       bitmap;
            uint8_t       *table;

            ret = qcow2_cache_get(q, &q->l2_cache, l2_off, &table);
            if (ret != QCOW2_OK)
                break;
            qcow2_l2_read_entry(q, table, idx, &entry, &bitmap);
            ret = qcow2_set_l2(q, l2_off, idx, (entry & ~L2E_OFFSET_MASK) | to, bitmap);
        }
    } else if ((ret == QCOW2_OK) && (kind == K_L2)) {
        for (uint32_t r = m->head[cl]; (ret == QCOW2_OK) && r; r = m->refs[r - 1].next) {
            const uint32_t table = m->refs[r - 1].table;
            const uint32_t idx   = m->refs[r - 1].index;
            uint8_t        field[8];

            if (!table) {
                q->l1[idx] = (q->l1[idx] & ~L1E_OFFSET_MASK) | to;
                qcow2_put_be64(field, q->l1[idx]);
                ret = qcow2_q_write(q, q->l1_offset + (uint64_t) idx * 8, field, sizeof(field));
            } else {
                const uint64_t at = q->snapshots[table - 1].l1_offset + (uint64_t) idx * 8;

                ret = qcow2_file_read(q->fp, at, field, sizeof(field));
                if (ret == QCOW2_OK) {
                    qcow2_put_be64(field, (qcow2_be64(field) & ~L1E_OFFSET_MASK) | to);
                    ret = qcow2_q_write(q, at, field, sizeof(field));
                }
            }
        }
        if (ret == QCOW2_OK) {
            qcow2_cache_drop(&q->l2_cache, from);
            m->l2_off[m->aux[cl]] = to;
        }
    } else if ((ret == QCOW2_OK) && (kind == K_RB)) {
        uint8_t field[8];

        q->rt[m->aux[cl]] = to;
        qcow2_put_be64(field, to);
        ret = qcow2_q_write(q, q->rt_offset + (uint64_t) m->aux[cl] * 8, field, sizeof(field));
        if (ret == QCOW2_OK)
            qcow2_cache_drop(&q->rb_cache, from);
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);

    /* The original goes. */
    if (ret == QCOW2_OK)
        ret = qcow2_update_refcount(q, from, -(int) refcount);
    if (ret != QCOW2_OK)
        return ret;

    m->kind[to >> q->cluster_bits] = kind;
    m->head[to >> q->cluster_bits] = m->head[cl];
    m->aux[to >> q->cluster_bits]  = m->aux[cl];
    m->kind[cl]                    = K_FREE;
    m->head[cl]                    = 0;
    *moved_to                      = to;
    return QCOW2_OK;
}

/* Finds a run of count free clusters that starts below limit, and takes
   it (reference count 1 each); *offset is 0 if there is none. */
static int
take_run_below(qcow2_t *q, uint64_t count, uint64_t limit, uint64_t *offset)
{
    int ret = qcow2_alloc_clusters(q, count, offset);

    if ((ret == QCOW2_OK) && (*offset >= limit)) {
        ret     = qcow2_free_clusters(q, *offset, count);
        *offset = 0;
    }
    return ret;
}

/* Moves a table that spans several clusters as a whole. */
static int
move_table(qcow2_t *q, uint8_t kind, uint32_t aux, int *moved)
{
    const uint64_t cs = q->cluster_size;
    uint64_t       start;
    uint64_t       clusters;
    uint64_t       to;
    uint8_t        hdr[12];
    int            ret;

    *moved = 0;
    switch (kind) {
        case K_L1:
            start    = q->l1_offset;
            clusters = qcow2_div_round_up((uint64_t) q->l1_size * 8, cs);
            break;
        case K_RT:
            start    = q->rt_offset;
            clusters = q->rt_clusters;
            break;
        case K_SNAP_L1:
            start    = q->snapshots[aux].l1_offset;
            clusters = qcow2_div_round_up((uint64_t) q->snapshots[aux].l1_size * 8, cs);
            break;
        default: /* K_SNAPTAB */
            start    = q->snapshots_offset;
            clusters = qcow2_div_round_up(q->snapshots_size, cs);
            break;
    }
    if (!clusters)
        return QCOW2_OK;

    ret = take_run_below(q, clusters, start, &to);
    if ((ret != QCOW2_OK) || !to)
        return ret;

    switch (kind) {
        case K_L1:
            ret = qcow2_write_table(q, to, q->l1, q->l1_size, clusters);
            if (ret == QCOW2_OK)
                ret = qcow2_q_flush(q);
            if (ret == QCOW2_OK)
                ret = qcow2_barrier(q);
            if (ret == QCOW2_OK)
                ret = qcow2_write_size_l1(q, q->size, q->l1_size, to);
            if (ret == QCOW2_OK)
                q->l1_offset = to;
            break;

        case K_RT:
            ret = qcow2_write_table(q, to, q->rt, q->rt_entries, clusters);
            if (ret == QCOW2_OK)
                ret = qcow2_q_flush(q);
            if (ret == QCOW2_OK)
                ret = qcow2_barrier(q);
            if (ret == QCOW2_OK) {
                qcow2_put_be64(hdr, to);
                qcow2_put_be32(hdr + 8, (uint32_t) clusters);
                ret = qcow2_q_write(q, H_RT_OFFSET, hdr, sizeof(hdr));
            }
            if (ret == QCOW2_OK)
                ret = qcow2_q_flush(q);
            if (ret == QCOW2_OK)
                q->rt_offset = to;
            break;

        case K_SNAP_L1:
            {
                uint8_t *copy = (uint8_t *) malloc((size_t) (clusters * cs));

                ret = copy ? qcow2_file_read(q->fp, start, copy, (size_t) (clusters * cs)) : QCOW2_ERR_NO_MEMORY;
                if (ret == QCOW2_OK)
                    ret = qcow2_q_write(q, to, copy, (size_t) (clusters * cs));
                free(copy);
                if (ret == QCOW2_OK)
                    ret = qcow2_q_flush(q);
                if (ret == QCOW2_OK)
                    ret = qcow2_barrier(q);
                if (ret == QCOW2_OK) {
                    q->snapshots[aux].l1_offset = to;
                    ret                         = qcow2_switch_snapshot_table(q, q->snapshots, q->nb_snapshots);
                    if (ret != QCOW2_OK)
                        q->snapshots[aux].l1_offset = start;
                }
                break;
            }

        default:
            /* The table is written anew at the lowest free run, the one just
               found; give it back first. */
            ret = qcow2_free_clusters(q, to, clusters);
            if (ret == QCOW2_OK)
                ret = qcow2_switch_snapshot_table(q, q->snapshots, q->nb_snapshots);
            *moved = (ret == QCOW2_OK);
            return ret;
    }

    if (ret == QCOW2_OK)
        ret = qcow2_free_clusters(q, start, clusters);
    *moved = (ret == QCOW2_OK);
    return ret;
}

static int
report(const qcow2_compact_options_t *o, int percent)
{
    if (o && o->progress)
        return o->progress(o->opaque, percent);
    return 0;
}

static int
all_zero(const uint8_t *p, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        if (p[i])
            return 0;
    }
    return 1;
}

/* Passes 1 and 2 over the clusters of the active image. */
static int
scan_clusters(qcow2_t *q, const qcow2_compact_options_t *o, qcow2_compact_result_t *r, int compress, int from, int to)
{
    const uint64_t cs      = q->cluster_size;
    const uint64_t entries = (uint64_t) 1 << q->l2_bits;
    const int      backing = (q->backing_type != BACKING_NONE);
    uint8_t       *buf     = (uint8_t *) malloc((size_t) cs);
    int            ret     = QCOW2_OK;

    if (!buf)
        return QCOW2_ERR_NO_MEMORY;

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->l1_size) && !r->stopped; i++) {
        const uint64_t l2_off = q->l1[i] & L1E_OFFSET_MASK;
        uint64_t       refcount;

        if (report(o, from + (int) ((uint64_t) (to - from) * i / (q->l1_size ? q->l1_size : 1)))) {
            r->stopped = 1;
            break;
        }
        if (!l2_off)
            continue;
        /* Tables shared with a snapshot are left alone. */
        ret = qcow2_get_refcount(q, l2_off, &refcount);
        if ((ret != QCOW2_OK) || (refcount != 1))
            continue;

        for (uint64_t j = 0; (ret == QCOW2_OK) && (j < entries); j++) {
            const uint64_t  guest = ((uint64_t) i << (q->cluster_bits + q->l2_bits)) + (j << q->cluster_bits);
            size_t          length;
            qcow2_cluster_t c;
            qcow2_cluster_t nc;

            if (guest >= q->size)
                break;
            length = ((q->size - guest) < cs) ? (size_t) (q->size - guest) : (size_t) cs;
            ret    = qcow2_lookup(q, guest, &c);
            if ((ret != QCOW2_OK) || (!c.compressed && !c.has_host))
                continue;
            if (!c.compressed) {
                ret = qcow2_get_refcount(q, c.host, &refcount);
                if ((ret != QCOW2_OK) || (refcount != 1))
                    continue;
            }

            if (compress) {
                int stored = 0;

                if (c.compressed || (c.alloc != q->sc_full))
                    continue;
                ret = qcow2_read_raw(q, guest, buf, length);
                if (ret == QCOW2_OK)
                    ret = qcow2_try_compress(q, guest, buf, length, &stored);
                r->compressed_clusters += stored ? 1 : 0;
                continue;
            }

            /* Zeroes: the allocated subclusters, or the compressed cluster,
               hold only zeroes; zero clusters that kept a host cluster. */
            if (c.compressed || c.alloc) {
                uint32_t zero = 0;

                ret = qcow2_read_raw(q, guest, buf, length);
                if (ret != QCOW2_OK)
                    break;
                if (c.compressed)
                    zero = all_zero(buf, length) ? q->sc_full : 0;
                else {
                    for (uint32_t sc = 0; sc < (q->extl2 ? 32u : 1u); sc++) {
                        const uint64_t at = (uint64_t) sc << q->sc_bits;

                        if (!(c.alloc & (1u << sc)) || (at >= length))
                            continue;
                        if (all_zero(buf + at, (size_t) ((length - at < (1ULL << q->sc_bits)) ? (length - at) : (1ULL << q->sc_bits))))
                            zero |= 1u << sc;
                    }
                }
                if (c.compressed ? !zero : (zero != c.alloc))
                    continue;
            }

            memset(&nc, 0, sizeof(nc));
            if (q->extl2)
                nc.zero = backing ? (c.zero | c.alloc | (c.compressed ? q->sc_full : 0)) : 0;
            else if (backing) {
                if (q->version < 3)
                    continue; /* Version 2 has no zero flag to cover the backing file. */
                nc.zero = 1;
            }
            ret = qcow2_set_mapping(q, guest, &nc);
            if (ret == QCOW2_OK)
                ret = qcow2_release_host(q, &c);
            r->zero_clusters++;
        }
    }

    free(buf);
    return ret;
}

int
qcow2_compact(qcow2_t *q, const qcow2_compact_options_t *o, qcow2_compact_result_t *result)
{
    qcow2_compact_result_t r;
    qcow2_check_result_t   check;
    map_t                  m;
    uint8_t               *buf = NULL;
    uint64_t               top;
    uint64_t               start_top;
    int                    bitmaps_moved = 0;
    int                    tracked;
    int                    ret;

    if (!q)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (q->backing_missing)
        return QCOW2_ERR_BACKING;

    memset(&r, 0, sizeof(r));
    memset(&m, 0, sizeof(m));
    r.file_size_before = (uint64_t) qcow2_file_length(q->fp);

    /* Leaked clusters would stop the moves; corruption stops everything. */
    ret = qcow2_check(q, 0, &check);
    if ((ret == QCOW2_OK) && check.corruptions)
        ret = QCOW2_ERR_CORRUPT;
    if ((ret == QCOW2_OK) && check.leaks)
        ret = qcow2_check(q, 1, &check);
    if (ret == QCOW2_OK)
        ret = qcow2_set_dirty(q, 1);
    if (ret != QCOW2_OK)
        return qcow2_check_corrupt(q, ret, "while compacting");

    /* The guest's data does not change: bitmaps record nothing. */
    tracked            = q->bitmaps_tracked;
    q->bitmaps_tracked = 0;
    if (!q->data_name)
        ret = scan_clusters(q, o, &r, 0, 0, (o && o->compress) ? 30 : 50);
    if ((ret == QCOW2_OK) && !r.stopped && o && o->compress && !q->crypto && !q->data_name)
        ret = scan_clusters(q, o, &r, 1, 30, 60);
    q->bitmaps_tracked = tracked;

    /* Pass 3: the last cluster into the lowest free one, until that is no
       longer below it. */
    buf = (uint8_t *) malloc(q->cluster_size);
    if ((ret == QCOW2_OK) && !buf)
        ret = QCOW2_ERR_NO_MEMORY;
    if (ret == QCOW2_OK)
        ret = used_top(q, q->rt_entries << q->rb_bits, &top);
    if (ret == QCOW2_OK)
        ret = map_build(q, &m, top);
    start_top = top;

    while ((ret == QCOW2_OK) && !r.stopped && (top > 1)) {
        const uint64_t cl = top - 1;
        uint64_t       free_cl;
        uint64_t       moved_to = 0;
        int            moved    = 0;

        if (report(o, 60 + (int) (40 * (start_top - top) / (start_top ? start_top : 1)))) {
            r.stopped = 1;
            break;
        }
        ret = lowest_free(q, cl, &free_cl);
        if ((ret != QCOW2_OK) || (free_cl >= cl))
            break;

        switch ((cl < m.n) ? m.kind[cl] : K_FIXED) {
            case K_DATA:
            case K_L2:
            case K_RB:
                ret   = move_cluster(q, &m, cl, buf, &moved_to);
                moved = (moved_to != 0);
                break;

            case K_L1:
            case K_RT:
            case K_SNAP_L1:
            case K_SNAPTAB:
                ret = move_table(q, m.kind[cl], m.aux[cl], &moved);
                if ((ret == QCOW2_OK) && moved) {
                    map_free(&m);
                    ret = map_build(q, &m, top);
                }
                break;

            case K_BITMAP:
                if (!bitmaps_moved) {
                    bitmaps_moved = 1;
                    ret           = qcow2_bitmaps_relocate(q);
                    moved         = 1;
                    map_free(&m);
                    if (ret == QCOW2_OK)
                        ret = map_build(q, &m, top);
                }
                break;

            default:
                break;
        }
        if ((ret != QCOW2_OK) || !moved)
            break;
        r.moved_clusters++;
        ret = used_top(q, top, &top);
    }
    map_free(&m);
    free(buf);

    if (ret == QCOW2_OK)
        ret = qcow2_trim_file(q);
    if (ret == QCOW2_OK)
        ret = qcow2_set_dirty(q, 0);
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    r.file_size_after = (uint64_t) qcow2_file_length(q->fp);
    if (ret == QCOW2_OK)
        report(o, 100);
    if (result)
        *result = r;
    return qcow2_check_corrupt(q, ret, "while compacting");
}
