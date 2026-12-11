/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          QCOW2 disk image backend: persistent dirty bitmaps.
 *
 *          Enabled ("auto") bitmaps are loaded at a writable open, marked
 *          in use, updated by every write and stored at close. Bitmaps can
 *          be added, removed, enabled, disabled, cleared and merged, and
 *          follow the image when it is resized; each such change writes
 *          the affected bitmaps and a new directory to fresh clusters,
 *          switches the header extension to them in one write, and only
 *          then frees the old ones, so that an interruption leaks at most.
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

#define BITMAP_KNOWN_FLAGS (BITMAP_IN_USE | BITMAP_AUTO | BITMAP_EXTRA_COMPAT)
#define BITMAP_ENTRY_FIXED 24u
#define BITMAP_MAX_NAME    1023u

static uint64_t
bits_for(uint64_t size, uint8_t granularity_bits)
{
    return qcow2_div_round_up(size, 1ULL << granularity_bits);
}

/* Clusters of bitmap data for an image of the given size. */
static uint32_t
data_clusters(const qcow2_t *q, uint64_t size, uint8_t granularity_bits)
{
    return (uint32_t) qcow2_div_round_up(qcow2_div_round_up(bits_for(size, granularity_bits), 8), q->cluster_size);
}

static uint64_t
table_clusters(const qcow2_t *q, uint32_t entries)
{
    const uint64_t n = qcow2_div_round_up((uint64_t) entries * 8, q->cluster_size);

    return n ? n : 1;
}

static void
bitmap_free_fields(qcow2_bitmap_t *b)
{
    free(b->name);
    free(b->extra);
    free(b->table);
    free(b->data);
    free(b->dirty);
    memset(b, 0, sizeof(*b));
}

void
qcow2_bitmaps_free(qcow2_t *q)
{
    for (uint32_t i = 0; q->bitmaps && (i < q->nb_bitmaps); i++)
        bitmap_free_fields(&q->bitmaps[i]);
    free(q->bitmaps);
    q->bitmaps         = NULL;
    q->bitmaps_tracked = 0;
}

/* Reads the bitmaps extension and directory. A directory that cannot be
   read leaves q->bitmaps NULL: the bitmaps are then neither maintained
   nor changed, and the extension is kept as it is.

   Without the bitmaps autoclear bit, a program that does not know bitmaps
   has written the image since they were stored: their clusters may have
   been freed and reused, so the extension describes nothing that belongs
   to the image any more. It is ignored, as QEMU does, and dropped at the
   next writable open; the bitmaps are never read, counted or freed. */
int
qcow2_bitmaps_load(qcow2_t *q, const uint8_t *ext, uint32_t length)
{
    uint8_t *dir;
    uint64_t pos = 0;

    if (length < 24)
        return QCOW2_ERR_CORRUPT;
    if ((q->version < 3) || !(q->autoclear & AUTOCLEAR_BITMAPS)) {
        pclog("QCOW2: %s: a program without bitmap support changed the image; its bitmaps are dropped as inconsistent\n",
              q->path);
        q->stale_bitmaps_ext = 1;
        return QCOW2_OK;
    }
    q->has_bitmaps_ext   = 1;
    q->nb_bitmaps        = qcow2_be32(ext);
    q->bitmap_dir_size   = qcow2_be64(ext + 8);
    q->bitmap_dir_offset = qcow2_be64(ext + 16);
    if (!q->nb_bitmaps || (q->nb_bitmaps > QCOW2_MAX_BITMAPS) || (q->bitmap_dir_size > QCOW2_MAX_BITMAP_DIR)
        || (q->bitmap_dir_offset & (q->cluster_size - 1)) || (q->bitmap_dir_offset > QCOW2_MAX_HOST_OFFSET)) {
        pclog("QCOW2: %s: bitmaps extension is not valid; bitmaps will not be maintained\n", q->path);
        return QCOW2_OK;
    }

    dir        = (uint8_t *) malloc((size_t) q->bitmap_dir_size + 1);
    q->bitmaps = (qcow2_bitmap_t *) calloc(q->nb_bitmaps, sizeof(qcow2_bitmap_t));
    if (!dir || !q->bitmaps) {
        free(dir);
        free(q->bitmaps);
        q->bitmaps = NULL;
        return QCOW2_ERR_NO_MEMORY;
    }
    if (qcow2_file_read(q->fp, q->bitmap_dir_offset, dir, (size_t) q->bitmap_dir_size) != QCOW2_OK)
        goto bad;

    for (uint32_t i = 0; i < q->nb_bitmaps; i++) {
        qcow2_bitmap_t *b = &q->bitmaps[i];
        uint16_t        name_size;
        uint32_t        extra_size;
        uint64_t        start = pos;

        if (pos + BITMAP_ENTRY_FIXED > q->bitmap_dir_size)
            goto bad;
        b->dir_pos          = pos;
        b->old_index        = (int) i;
        b->table_offset     = qcow2_be64(dir + pos);
        b->table_size       = qcow2_be32(dir + pos + 8);
        b->flags            = qcow2_be32(dir + pos + 12);
        b->type             = dir[pos + 16];
        b->granularity_bits = dir[pos + 17];
        name_size           = qcow2_be16(dir + pos + 18);
        extra_size          = qcow2_be32(dir + pos + 20);
        pos += (BITMAP_ENTRY_FIXED + (uint64_t) extra_size + name_size + 7) & ~7ULL;
        if ((pos > q->bitmap_dir_size) || (b->table_offset & (q->cluster_size - 1)) || !name_size
            || ((uint64_t) b->table_size * 8 > QCOW2_MAX_L1_BYTES))
            goto bad;

        b->extra_size = extra_size;
        b->extra      = (uint8_t *) malloc((size_t) extra_size + 1);
        b->name       = (char *) malloc((size_t) name_size + 1);
        if (!b->extra || !b->name)
            goto bad;
        memcpy(b->extra, dir + start + BITMAP_ENTRY_FIXED, extra_size);
        memcpy(b->name, dir + start + BITMAP_ENTRY_FIXED + extra_size, name_size);
        b->name[name_size] = '\0';

        /* Anything this backend does not understand is kept, never used. */
        b->foreign = (b->flags & ~BITMAP_KNOWN_FLAGS) || (b->type != 1) || (b->granularity_bits < 9)
            || (b->granularity_bits > 31) || (extra_size && !(b->flags & BITMAP_EXTRA_COMPAT));
    }
    free(dir);
    return QCOW2_OK;

bad:
    pclog("QCOW2: %s: bitmap directory is not valid; bitmaps will not be maintained\n", q->path);
    free(dir);
    for (uint32_t i = 0; i < q->nb_bitmaps; i++)
        bitmap_free_fields(&q->bitmaps[i]);
    free(q->bitmaps);
    q->bitmaps = NULL;
    return QCOW2_OK;
}

int
qcow2_bitmaps_extension(const qcow2_t *q, uint8_t *ext)
{
    if (q->has_bitmaps_ext && !q->bitmaps && q->nb_bitmaps)
        return -1;
    if (!q->nb_bitmaps)
        return 0;
    qcow2_put_be32(ext, q->nb_bitmaps);
    qcow2_put_be32(ext + 4, 0);
    qcow2_put_be64(ext + 8, q->bitmap_dir_size);
    qcow2_put_be64(ext + 16, q->bitmap_dir_offset);
    return 1;
}

/* Loads a bitmap's table and data, checked against an image of the given
   size. */
static int
bitmap_load(qcow2_t *q, qcow2_bitmap_t *b, uint64_t size)
{
    const uint64_t cs = q->cluster_size;
    int            ret;

    if (b->data)
        return QCOW2_OK;
    if (b->foreign || (b->table_size != data_clusters(q, size, b->granularity_bits)))
        return QCOW2_ERR_UNSUPPORTED;

    b->data  = (uint8_t *) calloc(b->table_size ? b->table_size : 1, (size_t) cs);
    b->dirty = (uint8_t *) calloc(b->table_size ? b->table_size : 1, 1);
    if (!b->data || !b->dirty)
        ret = QCOW2_ERR_NO_MEMORY;
    else
        ret = qcow2_load_table(q, b->table_offset, b->table_size, &b->table);

    for (uint32_t j = 0; (ret == QCOW2_OK) && (j < b->table_size); j++) {
        const uint64_t e   = b->table[j];
        const uint64_t off = e & L1E_OFFSET_MASK;

        if ((e & ~(L1E_OFFSET_MASK | 1ULL)) || (off && (e & 1)) || (off & (cs - 1)))
            ret = QCOW2_ERR_CORRUPT;
        else if (off)
            ret = qcow2_file_read(q->fp, off, b->data + (size_t) j * cs, (size_t) cs);
        else if (e & 1)
            memset(b->data + (size_t) j * cs, 0xff, (size_t) cs);
    }

    if (ret != QCOW2_OK) {
        free(b->table);
        free(b->data);
        free(b->dirty);
        b->table = NULL;
        b->data  = NULL;
        b->dirty = NULL;
        return ret;
    }
    b->bits = bits_for(size, b->granularity_bits);
    return QCOW2_OK;
}

/* On a writable open with the bitmaps autoclear bit: loads every enabled
   bitmap that is consistent, and marks it in use. Fails, so that the
   bitmaps become inconsistent, if any bitmap is not understood. */
int
qcow2_bitmaps_start(qcow2_t *q)
{
    int ret = QCOW2_OK;

    if (!q->bitmaps)
        return QCOW2_ERR_UNSUPPORTED;

    /* Everything must be understood before anything is written. */
    for (uint32_t i = 0; i < q->nb_bitmaps; i++) {
        const qcow2_bitmap_t *b = &q->bitmaps[i];

        if (b->foreign || (b->table_size != data_clusters(q, q->size, b->granularity_bits)))
            return QCOW2_ERR_UNSUPPORTED;
    }

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_bitmaps); i++) {
        qcow2_bitmap_t *b = &q->bitmaps[i];

        b->tracked = (b->flags & BITMAP_AUTO) && !(b->flags & BITMAP_IN_USE);
        if (b->tracked)
            ret = bitmap_load(q, b, q->size);
    }

    /* Mark them in use before the first guest write. */
    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_bitmaps); i++) {
        qcow2_bitmap_t *b = &q->bitmaps[i];
        uint8_t         flags[4];

        if (!b->tracked)
            continue;
        b->flags |= BITMAP_IN_USE;
        qcow2_put_be32(flags, b->flags);
        ret = qcow2_q_write(q, q->bitmap_dir_offset + b->dir_pos + 12, flags, sizeof(flags));
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);

    if (ret != QCOW2_OK) {
        for (uint32_t i = 0; i < q->nb_bitmaps; i++)
            q->bitmaps[i].tracked = 0;
        pclog("QCOW2: %s: cannot maintain the persistent bitmaps; they become inconsistent\n", q->path);
        return ret;
    }
    q->bitmaps_tracked = 1;
    return QCOW2_OK;
}

static void
set_bits(qcow2_t *q, qcow2_bitmap_t *b, uint64_t first, uint64_t last)
{
    if (!b->bits)
        return;
    if (last >= b->bits)
        last = b->bits - 1;
    for (uint64_t bit = first; bit <= last; bit++) {
        b->data[bit >> 3] |= (uint8_t) (1u << (bit & 7));
        if (b->dirty)
            b->dirty[(bit >> 3) >> q->cluster_bits] = 1;
    }
}

void
qcow2_bitmaps_mark(qcow2_t *q, uint64_t offset, uint64_t length)
{
    if (!q->bitmaps_tracked || !length)
        return;
    for (uint32_t i = 0; i < q->nb_bitmaps; i++) {
        qcow2_bitmap_t *b = &q->bitmaps[i];

        if (b->tracked)
            set_bits(q, b, offset >> b->granularity_bits, (offset + length - 1) >> b->granularity_bits);
    }
}

static int
all_bytes(const uint8_t *p, size_t length, uint8_t value)
{
    for (size_t i = 0; i < length; i++) {
        if (p[i] != value)
            return 0;
    }
    return 1;
}

/* Writes the changed data clusters of a loaded bitmap where they are and
   then its table; clusters that are no longer needed are freed only after
   the table stops pointing at them. */
static int
bitmap_store_data(qcow2_t *q, qcow2_bitmap_t *b)
{
    const uint64_t cs      = q->cluster_size;
    uint64_t      *release = (uint64_t *) calloc(b->table_size ? b->table_size : 1, sizeof(uint64_t));
    uint32_t       nfree   = 0;
    int            changed = 0;
    int            ret     = QCOW2_OK;

    if (!release)
        return QCOW2_ERR_NO_MEMORY;

    for (uint32_t j = 0; (ret == QCOW2_OK) && (j < b->table_size); j++) {
        const uint8_t *data = b->data + (size_t) j * cs;
        const uint64_t old  = b->table[j] & L1E_OFFSET_MASK;
        const int      zero = all_bytes(data, (size_t) cs, 0x00);
        const int      ones = !zero && all_bytes(data, (size_t) cs, 0xff);
        uint64_t       refcount;

        if (!b->dirty[j])
            continue;
        if (zero || ones) {
            if (b->table[j] != (ones ? 1ULL : 0ULL)) {
                b->table[j] = ones ? 1 : 0;
                changed     = 1;
                if (old)
                    release[nfree++] = old;
            }
            continue;
        }

        refcount = 0;
        if (old)
            ret = qcow2_get_refcount(q, old, &refcount);
        if ((ret == QCOW2_OK) && (refcount == 1))
            ret = qcow2_q_write(q, old, data, (size_t) cs);
        else if (ret == QCOW2_OK) {
            uint64_t fresh;

            ret = qcow2_alloc_clusters(q, 1, &fresh);
            if (ret == QCOW2_OK)
                ret = qcow2_q_write(q, fresh, data, (size_t) cs);
            if (ret == QCOW2_OK) {
                b->table[j] = fresh;
                changed     = 1;
                if (old)
                    release[nfree++] = old;
            }
        }
    }
    if ((ret == QCOW2_OK) && changed)
        ret = qcow2_write_table(q, b->table_offset, b->table, b->table_size, table_clusters(q, b->table_size));
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    for (uint32_t k = 0; (ret == QCOW2_OK) && (k < nfree); k++)
        ret = qcow2_update_refcount(q, release[k], -1);
    if (ret == QCOW2_OK)
        memset(b->dirty, 0, b->table_size ? b->table_size : 1);
    free(release);
    return ret;
}

/* Writes the bitmaps back and marks them consistent again. */
int
qcow2_bitmaps_store(qcow2_t *q)
{
    int ret = QCOW2_OK;

    if (!q->bitmaps_tracked || q->read_only)
        return QCOW2_OK;

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_bitmaps); i++) {
        qcow2_bitmap_t *b = &q->bitmaps[i];
        uint8_t         flags[4];

        if (!b->tracked)
            continue;
        ret = bitmap_store_data(q, b);
        if (ret == QCOW2_OK) {
            b->flags &= ~BITMAP_IN_USE;
            qcow2_put_be32(flags, b->flags);
            ret = qcow2_q_write(q, q->bitmap_dir_offset + b->dir_pos + 12, flags, sizeof(flags));
        }
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    return ret;
}

/* Frees the clusters of a bitmap's table and data. */
static int
bitmap_free_clusters(qcow2_t *q, const qcow2_bitmap_t *b)
{
    uint64_t *table = NULL;
    int       ret;

    if (b->table)
        ret = QCOW2_OK;
    else
        ret = qcow2_load_table(q, b->table_offset, b->table_size, &table);
    for (uint32_t j = 0; (ret == QCOW2_OK) && (j < b->table_size); j++) {
        const uint64_t off = (b->table ? b->table[j] : table[j]) & L1E_OFFSET_MASK;

        if (off)
            ret = qcow2_update_refcount(q, off, -1);
    }
    free(table);
    if ((ret == QCOW2_OK) && b->table_offset)
        ret = qcow2_free_clusters(q, b->table_offset, table_clusters(q, b->table_size));
    return ret;
}

static uint64_t
entry_size(const qcow2_bitmap_t *b)
{
    return (BITMAP_ENTRY_FIXED + b->extra_size + strlen(b->name) + 7) & ~7ULL;
}

/* Makes list the bitmap directory: bitmaps marked rewrite get fresh
   tables and data clusters, the others keep theirs. Takes over list and
   the fields it holds; the old directory's bitmaps that list does not keep
   are freed after the switch. */
static int
bitmaps_commit(qcow2_t *q, qcow2_bitmap_t *list, uint32_t count)
{
    const uint64_t  cs           = q->cluster_size;
    qcow2_bitmap_t *old          = q->bitmaps;
    const uint32_t  old_count    = q->bitmaps ? q->nb_bitmaps : 0;
    const uint64_t  old_dir      = q->bitmap_dir_offset;
    const uint64_t  old_dir_size = q->bitmap_dir_size;
    const int       old_tracked  = q->bitmaps_tracked;
    const int       old_has_ext  = q->has_bitmaps_ext;
    const uint64_t  old_autoclr  = q->autoclear;
    uint64_t      **new_tables   = (uint64_t **) calloc(count ? count : 1, sizeof(uint64_t *));
    uint64_t       *new_offsets  = (uint64_t *) calloc(count ? count : 1, sizeof(uint64_t));
    char           *kept         = (char *) calloc(old_count ? old_count : 1, 1);
    uint64_t        dir_size     = 0;
    uint64_t        dir_offset   = 0;
    uint8_t        *dir          = NULL;
    uint8_t         field[8];
    int             ret = QCOW2_OK;

    if (!new_tables || !new_offsets || !kept) {
        ret = QCOW2_ERR_NO_MEMORY;
        goto fail;
    }

    /* Data and tables of the rewritten bitmaps. */
    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < count); i++) {
        qcow2_bitmap_t *b = &list[i];
        uint64_t       *t;

        if (!b->rewrite)
            continue;
        b->table_size = data_clusters(q, q->size, b->granularity_bits);
        t             = (uint64_t *) calloc(b->table_size ? b->table_size : 1, sizeof(uint64_t));
        new_tables[i] = t;
        if (!t) {
            ret = QCOW2_ERR_NO_MEMORY;
            break;
        }
        for (uint32_t j = 0; (ret == QCOW2_OK) && (j < b->table_size); j++) {
            const uint8_t *data = b->data + (size_t) j * cs;

            if (all_bytes(data, (size_t) cs, 0x00))
                continue;
            if (all_bytes(data, (size_t) cs, 0xff)) {
                t[j] = 1;
                continue;
            }
            ret = qcow2_alloc_clusters(q, 1, &t[j]);
            if (ret == QCOW2_OK)
                ret = qcow2_q_write(q, t[j], data, (size_t) cs);
        }
        if (ret == QCOW2_OK)
            ret = qcow2_alloc_clusters(q, table_clusters(q, b->table_size), &new_offsets[i]);
        if (ret == QCOW2_OK)
            ret = qcow2_write_table(q, new_offsets[i], t, b->table_size, table_clusters(q, b->table_size));
    }
    if (ret != QCOW2_OK)
        goto fail;

    /* The directory; enabled bitmaps that this session keeps up to date
       are stored in use, as they are while the image is open. */
    for (uint32_t i = 0; i < count; i++)
        dir_size += entry_size(&list[i]);
    if (dir_size > QCOW2_MAX_BITMAP_DIR) {
        ret = QCOW2_ERR_TOO_LARGE;
        goto fail;
    }
    if (count) {
        uint64_t pos = 0;

        dir = (uint8_t *) calloc((size_t) qcow2_div_round_up(dir_size, cs), (size_t) cs);
        if (!dir) {
            ret = QCOW2_ERR_NO_MEMORY;
            goto fail;
        }
        for (uint32_t i = 0; i < count; i++) {
            const qcow2_bitmap_t *b        = &list[i];
            const size_t          name_len = strlen(b->name);

            qcow2_put_be64(dir + pos, b->rewrite ? new_offsets[i] : b->table_offset);
            qcow2_put_be32(dir + pos + 8, b->table_size);
            qcow2_put_be32(dir + pos + 12, b->tracked ? (b->flags | BITMAP_IN_USE) : b->flags);
            dir[pos + 16] = b->type;
            dir[pos + 17] = b->granularity_bits;
            qcow2_put_be16(dir + pos + 18, (uint16_t) name_len);
            qcow2_put_be32(dir + pos + 20, b->extra_size);
            memcpy(dir + pos + BITMAP_ENTRY_FIXED, b->extra, b->extra_size);
            memcpy(dir + pos + BITMAP_ENTRY_FIXED + b->extra_size, b->name, name_len);
            pos += entry_size(b);
        }
        ret = qcow2_alloc_clusters(q, qcow2_div_round_up(dir_size, cs), &dir_offset);
        if (ret == QCOW2_OK)
            ret = qcow2_q_write(q, dir_offset, dir, (size_t) (qcow2_div_round_up(dir_size, cs) * cs));
        free(dir);
        dir = NULL;
    }
    if (ret == QCOW2_OK)
        ret = qcow2_q_flush(q);
    if (ret == QCOW2_OK)
        ret = qcow2_barrier(q);
    if (ret != QCOW2_OK)
        goto fail;

    for (uint32_t i = 0; i < count; i++) {
        if (list[i].old_index >= 0)
            kept[list[i].old_index] = list[i].rewrite ? 2 : 1;
    }

    /* Switch: the header extension names the new directory. */
    q->bitmaps           = list;
    q->nb_bitmaps        = count;
    q->has_bitmaps_ext   = (count != 0);
    q->bitmap_dir_offset = dir_offset;
    q->bitmap_dir_size   = dir_size;
    if (!count)
        q->bitmaps_tracked = 0;
    else if (!old_count)
        q->bitmaps_tracked = 1;
    ret = qcow2_write_header_extensions(q, q->backing_name, q->backing_format);
    if (ret == QCOW2_OK) {
        q->autoclear = q->bitmaps_tracked ? (q->autoclear | AUTOCLEAR_BITMAPS) : (q->autoclear & ~AUTOCLEAR_BITMAPS);
        if (q->autoclear != old_autoclr) {
            qcow2_put_be64(field, q->autoclear);
            ret = qcow2_q_write(q, H_AUTOCLEAR, field, sizeof(field));
            if (ret == QCOW2_OK)
                ret = qcow2_q_flush(q);
        }
        if (ret != QCOW2_OK) {
            /* The directory is in place; the bitmaps only read as
               inconsistent until the bit is written. */
            goto done;
        }
    } else {
        q->bitmaps           = old;
        q->nb_bitmaps        = old_count;
        q->has_bitmaps_ext   = old_has_ext;
        q->bitmap_dir_offset = old_dir;
        q->bitmap_dir_size   = old_dir_size;
        q->bitmaps_tracked   = old_tracked;
        goto fail;
    }

    /* The old structures go first, while the old tables are at hand; then
       the new tables become the live ones. */
    if (old_dir)
        ret = qcow2_free_clusters(q, old_dir, qcow2_div_round_up(old_dir_size, cs));
    for (uint32_t k = 0; (ret == QCOW2_OK) && (k < old_count); k++) {
        if (kept[k] != 1)
            ret = bitmap_free_clusters(q, &old[k]);
    }

done:
    for (uint32_t i = 0, pos = 0; i < count; i++) {
        qcow2_bitmap_t *b = &list[i];

        b->dir_pos = pos;
        pos += (uint32_t) entry_size(b);
        if (b->rewrite) {
            free(b->table); /* The old table array, shared with the old entry. */
            b->table        = new_tables[i];
            b->table_offset = new_offsets[i];
            new_tables[i]   = NULL;
            if (b->dirty)
                memset(b->dirty, 0, b->table_size ? b->table_size : 1);
        }
        b->rewrite   = 0;
        b->old_index = (int) i;
    }
    for (uint32_t k = 0; k < old_count; k++) {
        if (!kept[k])
            bitmap_free_fields(&old[k]); /* Removed: its fields were not handed over. */
    }
    free(old);
    free(new_tables);
    free(new_offsets);
    free(kept);
    return ret;

fail:
    /* Nothing the header names changed; clusters written for the new
       structures leak, which is harmless. */
    for (uint32_t i = 0; new_tables && (i < count); i++)
        free(new_tables[i]);
    free(new_tables);
    free(new_offsets);
    free(kept);
    free(dir);
    return ret;
}

/* A copy of the directory to change and commit; the fields are shared
   with the current one until the commit takes them over. */
static qcow2_bitmap_t *
copy_list(const qcow2_t *q, uint32_t extra)
{
    qcow2_bitmap_t *list = (qcow2_bitmap_t *) calloc((size_t) q->nb_bitmaps + extra + 1, sizeof(qcow2_bitmap_t));

    if (list && q->nb_bitmaps)
        memcpy(list, q->bitmaps, q->nb_bitmaps * sizeof(qcow2_bitmap_t));
    for (uint32_t i = 0; list && (i < q->nb_bitmaps); i++) {
        list[i].old_index = (int) i;
        list[i].rewrite   = 0;
    }
    return list;
}

static int
find_bitmap(const qcow2_t *q, const char *name)
{
    for (uint32_t i = 0; q->bitmaps && (i < q->nb_bitmaps); i++) {
        if (!strcmp(q->bitmaps[i].name, name))
            return (int) i;
    }
    return -1;
}

/* Changes other than removal need bitmaps this session understands and
   keeps consistent. */
static int
can_manage(const qcow2_t *q)
{
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (q->version < 3)
        return QCOW2_ERR_UNSUPPORTED; /* Bitmaps need the autoclear field. */
    if (q->has_bitmaps_ext && q->nb_bitmaps && (!q->bitmaps || !q->bitmaps_tracked))
        return QCOW2_ERR_UNSUPPORTED;
    return QCOW2_OK;
}

int
qcow2_bitmap_count(const qcow2_t *q)
{
    return (q && q->bitmaps) ? (int) q->nb_bitmaps : 0;
}

int
qcow2_bitmap_get(qcow2_t *q, int index, qcow2_bitmap_info_t *info)
{
    qcow2_bitmap_t *b;

    if (!q || !info || !q->bitmaps || (index < 0) || ((uint32_t) index >= q->nb_bitmaps))
        return QCOW2_ERR_INVALID_PARAM;
    b = &q->bitmaps[index];
    memset(info, 0, sizeof(*info));
    snprintf(info->name, sizeof(info->name), "%s", b->name);
    info->granularity = 1ULL << (b->granularity_bits & 63);
    info->enabled     = !!(b->flags & BITMAP_AUTO);
    /* An enabled bitmap that this session does not keep up to date on a
       writable image misses the guest's writes: it is inconsistent too. */
    info->in_use = !b->tracked && ((b->flags & BITMAP_IN_USE) || ((b->flags & BITMAP_AUTO) && !q->read_only));
    info->foreign     = b->foreign;
    info->dirty_bytes = UINT64_MAX;

    if (!b->foreign && (bitmap_load(q, b, q->size) == QCOW2_OK)) {
        uint64_t set = 0;

        for (uint64_t bit = 0; bit < b->bits; bit++)
            set += (b->data[bit >> 3] >> (bit & 7)) & 1;
        info->dirty_bytes = set << b->granularity_bits;
        if (info->dirty_bytes > q->size)
            info->dirty_bytes = q->size;
    }
    return QCOW2_OK;
}

int
qcow2_bitmap_add(qcow2_t *q, const char *name, uint64_t granularity, int enabled)
{
    qcow2_bitmap_t *list;
    qcow2_bitmap_t *b;
    uint8_t         bits = 0;
    int             ret;

    if (!q || !name || !*name || (strlen(name) > BITMAP_MAX_NAME))
        return QCOW2_ERR_INVALID_PARAM;
    ret = can_manage(q);
    if (ret != QCOW2_OK)
        return ret;
    if (find_bitmap(q, name) >= 0)
        return QCOW2_ERR_EXISTS;
    if (q->nb_bitmaps >= QCOW2_MAX_BITMAPS)
        return QCOW2_ERR_TOO_LARGE;
    if (!granularity)
        granularity = q->cluster_size;
    while ((bits < 63) && ((1ULL << bits) < granularity))
        bits++;
    if (((1ULL << bits) != granularity) || (bits < 9) || (bits > 31))
        return QCOW2_ERR_INVALID_PARAM;

    list = copy_list(q, 1);
    if (!list)
        return QCOW2_ERR_NO_MEMORY;
    b                   = &list[q->nb_bitmaps];
    b->name             = qcow2_strdup(name);
    b->extra            = (uint8_t *) calloc(1, 1);
    b->type             = 1;
    b->granularity_bits = bits;
    b->flags            = enabled ? BITMAP_AUTO : 0;
    b->tracked          = !!enabled;
    b->rewrite          = 1;
    b->old_index        = -1;
    b->bits             = bits_for(q->size, bits);
    b->table_size       = data_clusters(q, q->size, bits);
    b->data             = (uint8_t *) calloc(b->table_size ? b->table_size : 1, q->cluster_size);
    b->dirty            = (uint8_t *) calloc(b->table_size ? b->table_size : 1, 1);
    if (!b->name || !b->extra || !b->data || !b->dirty) {
        bitmap_free_fields(b);
        free(list);
        return QCOW2_ERR_NO_MEMORY;
    }

    ret = bitmaps_commit(q, list, q->nb_bitmaps + 1);
    if (ret != QCOW2_OK) {
        if (q->bitmaps != list) {
            bitmap_free_fields(b);
            free(list);
        }
        return qcow2_check_corrupt(q, ret, "while adding a bitmap");
    }
    return QCOW2_OK;
}

int
qcow2_bitmap_remove(qcow2_t *q, const char *name)
{
    qcow2_bitmap_t *list;
    int             index;
    int             ret;

    if (!q || !name)
        return QCOW2_ERR_INVALID_PARAM;
    if (q->read_only)
        return QCOW2_ERR_READ_ONLY;
    if (q->has_bitmaps_ext && q->nb_bitmaps && !q->bitmaps)
        return QCOW2_ERR_UNSUPPORTED;
    index = find_bitmap(q, name);
    if (index < 0)
        return QCOW2_ERR_NOT_FOUND;

    list = copy_list(q, 0);
    if (!list)
        return QCOW2_ERR_NO_MEMORY;
    memmove(&list[index], &list[index + 1], (q->nb_bitmaps - (uint32_t) index - 1) * sizeof(qcow2_bitmap_t));
    ret = bitmaps_commit(q, list, q->nb_bitmaps - 1);
    if (ret != QCOW2_OK) {
        if (q->bitmaps != list)
            free(list);
        return qcow2_check_corrupt(q, ret, "while removing a bitmap");
    }
    return QCOW2_OK;
}

/* Runs a change on one bitmap of a copy of the directory and commits it. */
static int
change_bitmap(qcow2_t *q, const char *name, int (*change)(qcow2_t *q, qcow2_bitmap_t *b, void *arg), void *arg)
{
    qcow2_bitmap_t *list;
    int             index;
    int             ret;

    if (!q || !name)
        return QCOW2_ERR_INVALID_PARAM;
    ret = can_manage(q);
    if (ret != QCOW2_OK)
        return ret;
    index = find_bitmap(q, name);
    if (index < 0)
        return QCOW2_ERR_NOT_FOUND;
    if (q->bitmaps[index].foreign)
        return QCOW2_ERR_UNSUPPORTED;
    if ((q->bitmaps[index].flags & BITMAP_IN_USE) && !q->bitmaps[index].tracked)
        return QCOW2_ERR_UNSUPPORTED; /* Inconsistent: only removal makes sense. */
    ret = bitmap_load(q, &q->bitmaps[index], q->size);
    if (ret != QCOW2_OK)
        return ret;

    list = copy_list(q, 0);
    if (!list)
        return QCOW2_ERR_NO_MEMORY;
    ret = change(q, &list[index], arg);
    if (ret == QCOW2_OK)
        ret = bitmaps_commit(q, list, q->nb_bitmaps);
    if ((ret != QCOW2_OK) && (q->bitmaps != list))
        free(list);
    return qcow2_check_corrupt(q, ret, "while changing a bitmap");
}

static int
do_enable(qcow2_t *q, qcow2_bitmap_t *b, void *arg)
{
    (void) q;
    if (*(const int *) arg) {
        b->flags |= BITMAP_AUTO;
        b->tracked = 1;
    } else {
        /* Its last state is stored with it. */
        b->flags &= ~(BITMAP_AUTO | BITMAP_IN_USE);
        b->tracked = 0;
        b->rewrite = 1;
    }
    return QCOW2_OK;
}

int
qcow2_bitmap_enable(qcow2_t *q, const char *name, int enabled)
{
    return change_bitmap(q, name, do_enable, &enabled);
}

static int
do_clear(qcow2_t *q, qcow2_bitmap_t *b, void *arg)
{
    (void) arg;
    memset(b->data, 0, (size_t) (b->table_size ? b->table_size : 1) * q->cluster_size);
    b->rewrite = 1;
    return QCOW2_OK;
}

int
qcow2_bitmap_clear(qcow2_t *q, const char *name)
{
    return change_bitmap(q, name, do_clear, NULL);
}

static int
do_merge(qcow2_t *q, qcow2_bitmap_t *b, void *arg)
{
    qcow2_bitmap_t *src = (qcow2_bitmap_t *) arg;

    /* Each granule set in the source marks the bytes it covers. */
    for (uint64_t bit = 0; bit < src->bits; bit++) {
        uint64_t start;
        uint64_t end;

        if (!((src->data[bit >> 3] >> (bit & 7)) & 1))
            continue;
        start = bit << src->granularity_bits;
        end   = ((bit + 1) << src->granularity_bits) - 1;
        if (end >= q->size)
            end = q->size - 1;
        set_bits(q, b, start >> b->granularity_bits, end >> b->granularity_bits);
    }
    b->rewrite = 1;
    return QCOW2_OK;
}

int
qcow2_bitmap_merge(qcow2_t *q, const char *target, const char *source)
{
    int index;
    int ret;

    if (!q || !target || !source)
        return QCOW2_ERR_INVALID_PARAM;
    index = find_bitmap(q, source);
    if (index < 0)
        return QCOW2_ERR_NOT_FOUND;
    if (q->bitmaps[index].foreign || ((q->bitmaps[index].flags & BITMAP_IN_USE) && !q->bitmaps[index].tracked))
        return QCOW2_ERR_UNSUPPORTED;
    ret = bitmap_load(q, &q->bitmaps[index], q->size);
    if (ret != QCOW2_OK)
        return ret;
    if (!strcmp(target, source))
        return QCOW2_OK;
    return change_bitmap(q, target, do_merge, &q->bitmaps[index]);
}

/* Bitmaps follow the image when it is resized, as in QEMU: all of them
   must be understood. */
int
qcow2_bitmaps_resizable(const qcow2_t *q)
{
    if (!q->has_bitmaps_ext || !q->nb_bitmaps)
        return 1;
    if (!q->bitmaps)
        return 0;
    for (uint32_t i = 0; i < q->nb_bitmaps; i++) {
        if (q->bitmaps[i].foreign)
            return 0;
    }
    return 1;
}

/* Called once q->size holds the new size. New granules are clear; bits
   past a new, smaller end are dropped. */
int
qcow2_bitmaps_resize(qcow2_t *q, uint64_t old_size)
{
    const uint64_t  cs = q->cluster_size;
    qcow2_bitmap_t *list;
    int             ret = QCOW2_OK;

    if (!q->has_bitmaps_ext || !q->nb_bitmaps || (old_size == q->size))
        return QCOW2_OK;
    if (!qcow2_bitmaps_resizable(q))
        return QCOW2_ERR_UNSUPPORTED;

    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_bitmaps); i++)
        ret = bitmap_load(q, &q->bitmaps[i], old_size);
    if (ret != QCOW2_OK)
        return ret;

    for (uint32_t i = 0; i < q->nb_bitmaps; i++) {
        qcow2_bitmap_t *b         = &q->bitmaps[i];
        const uint32_t  old_count = b->table_size;
        const uint32_t  new_count = data_clusters(q, q->size, b->granularity_bits);
        const uint64_t  new_bits  = bits_for(q->size, b->granularity_bits);
        uint8_t        *data      = (uint8_t *) realloc(b->data, (size_t) (new_count ? new_count : 1) * cs);
        uint8_t        *dirty     = (uint8_t *) realloc(b->dirty, new_count ? new_count : 1);

        if (data)
            b->data = data;
        if (dirty)
            b->dirty = dirty;
        if (!data || !dirty)
            return QCOW2_ERR_NO_MEMORY;
        if (new_count > old_count) {
            memset(b->data + (size_t) old_count * cs, 0, (size_t) (new_count - old_count) * cs);
            memset(b->dirty + old_count, 0, new_count - old_count);
        }
        for (uint64_t bit = new_bits; bit < (uint64_t) new_count * cs * 8; bit++)
            b->data[bit >> 3] &= (uint8_t) ~(1u << (bit & 7));
        b->bits = new_bits;
    }

    list = copy_list(q, 0);
    if (!list)
        return QCOW2_ERR_NO_MEMORY;
    for (uint32_t i = 0; i < q->nb_bitmaps; i++)
        list[i].rewrite = 1;
    ret = bitmaps_commit(q, list, q->nb_bitmaps);
    if ((ret != QCOW2_OK) && (q->bitmaps != list))
        free(list);
    return qcow2_check_corrupt(q, ret, "while resizing the bitmaps");
}

/* Writes every bitmap to fresh clusters, the lowest free ones; used when
   the file is compacted. */
int
qcow2_bitmaps_relocate(qcow2_t *q)
{
    qcow2_bitmap_t *list;
    int             ret = QCOW2_OK;

    if (!q->has_bitmaps_ext || !q->nb_bitmaps)
        return QCOW2_OK;
    if (!qcow2_bitmaps_resizable(q))
        return QCOW2_ERR_UNSUPPORTED;
    for (uint32_t i = 0; (ret == QCOW2_OK) && (i < q->nb_bitmaps); i++)
        ret = bitmap_load(q, &q->bitmaps[i], q->size);
    if (ret != QCOW2_OK)
        return ret;

    list = copy_list(q, 0);
    if (!list)
        return QCOW2_ERR_NO_MEMORY;
    for (uint32_t i = 0; i < q->nb_bitmaps; i++)
        list[i].rewrite = 1;
    ret = bitmaps_commit(q, list, q->nb_bitmaps);
    if ((ret != QCOW2_OK) && (q->bitmaps != list))
        free(list);
    return ret;
}
