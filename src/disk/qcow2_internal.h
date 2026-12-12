/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Internals shared by the parts of the QCOW2 backend:
 *          qcow2.c (host I/O, reference counts, mapping, guest I/O),
 *          qcow2_open.c (opening, creating) and qcow2_meta.c (snapshots,
 *          checks and repair, bitmaps, chain operations).
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#ifndef EMU_QCOW2_INTERNAL_H
#define EMU_QCOW2_INTERNAL_H

#include <stdint.h>
#include <stdio.h>
#ifdef QCOW2_HAVE_ZSTD
#    include <zstd.h>
#endif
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
#define QCOW2_MAX_SNAPSHOTS      65536u
#define QCOW2_MAX_SNAPSHOT_TABLE 0x4000000ULL /* 64 MiB, as in QEMU. */
#define QCOW2_MAX_BITMAPS        65535u
#define QCOW2_MAX_BITMAP_DIR     0x4000000ULL
#define QCOW2_MAX_ALLOC          0x20000000ULL /* 512 MiB, QEMU's largest bitmap. */
#define QCOW2_MAX_RESERVED       16
#define QCOW2_MAX_FREED          256 /* Ranges of freed clusters waiting for a sync. */

/* Header field offsets. */
#define H_MAGIC               0
#define H_VERSION             4
#define H_BACKING_OFFSET      8
#define H_BACKING_SIZE        16
#define H_CLUSTER_BITS        20
#define H_SIZE                24
#define H_CRYPT_METHOD        32
#define H_L1_SIZE             36
#define H_L1_OFFSET           40
#define H_RT_OFFSET           48
#define H_RT_CLUSTERS         56
#define H_NB_SNAPSHOTS        60
#define H_SNAPSHOTS_OFFSET    64
#define H_INCOMPATIBLE        72
#define H_COMPATIBLE          80
#define H_AUTOCLEAR           88
#define H_REFCOUNT_ORDER      96
#define H_HEADER_LENGTH       100
#define H_COMPRESSION_TYPE    104

#define INCOMPAT_DIRTY        (1ULL << 0)
#define INCOMPAT_CORRUPT      (1ULL << 1)
#define INCOMPAT_DATA_FILE    (1ULL << 2)
#define INCOMPAT_COMPRESSION  (1ULL << 3)
#define INCOMPAT_EXTL2        (1ULL << 4)
#define INCOMPAT_KNOWN        (INCOMPAT_DIRTY | INCOMPAT_CORRUPT | INCOMPAT_DATA_FILE | INCOMPAT_COMPRESSION | INCOMPAT_EXTL2)
#define COMPAT_LAZY_REFCOUNTS (1ULL << 0)
#define AUTOCLEAR_BITMAPS     (1ULL << 0)
#define AUTOCLEAR_DATA_RAW    (1ULL << 1)

#define COMPRESSION_DEFLATE   0u
#define COMPRESSION_ZSTD      1u

#define EXT_END               0x00000000u
#define EXT_BACKING_FORMAT    0xe2792acau
#define EXT_FEATURE_TABLE     0x6803f857u
#define EXT_BITMAPS           0x23852875u
#define EXT_DATA_FILE         0x44415441u

#define OFLAG_COPIED          (1ULL << 63)
#define OFLAG_COMPRESSED      (1ULL << 62)
#define OFLAG_ZERO            (1ULL << 0)
#define L1E_OFFSET_MASK       0x00fffffffffffe00ULL
#define L1E_RESERVED          0x7f000000000001ffULL
#define L2E_OFFSET_MASK       0x00fffffffffffe00ULL
#define L2E_STD_RESERVED      0x3f000000000001feULL
#define L2E_EXT_RESERVED      0x3f000000000001ffULL
#define REFT_OFFSET_MASK      0xfffffffffffffe00ULL

enum {
    BACKING_NONE = 0,
    BACKING_RAW,
    BACKING_QCOW2,
    BACKING_VHD
};

/* A decoded L2 entry. Without subclusters, a cluster is one subcluster and
   the masks use bit 0 only. */
typedef struct qcow2_cluster_t {
    int      compressed;
    uint64_t entry;    /* First word as stored. */
    uint64_t host;     /* Host offset of a standard cluster. */
    int      has_host; /* A host cluster is attached (offset 0 counts in data files). */
    int      copied;
    uint32_t alloc; /* Subclusters stored in the host cluster. */
    uint32_t zero;  /* Subclusters that read as zeroes. */
} qcow2_cluster_t;

typedef struct qcow2_cache_t {
    uint64_t offset[QCOW2_CACHE_SLOTS]; /* 0: empty, cluster 0 is never cached. */
    uint64_t used[QCOW2_CACHE_SLOTS];
    uint8_t *data[QCOW2_CACHE_SLOTS];
    uint64_t tick;
} qcow2_cache_t;

typedef struct qcow2_snapshot_t {
    uint64_t l1_offset;
    uint32_t l1_size;
    char    *id;
    char    *name;
    uint32_t date_sec;
    uint32_t date_nsec;
    uint64_t vm_clock_nsec;
    uint32_t vm_state_size32;
    uint32_t extra_size;
    uint8_t *extra; /* Kept verbatim; fields below are decoded from it. */
    uint64_t vm_state_size;
    uint64_t disk_size; /* 0: not recorded. */
    int      has_disk_size;
} qcow2_snapshot_t;

typedef struct qcow2_bitmap_t {
    char     *name;
    uint8_t  *extra; /* Kept verbatim. */
    uint32_t  extra_size;
    uint64_t  table_offset;
    uint32_t  table_size;
    uint32_t  flags;
    uint8_t   type;
    uint8_t   granularity_bits;
    int       foreign; /* Not understood: kept as it is, never used. */
    uint64_t  dir_pos; /* Offset of the entry within the directory. */
    int       tracked; /* Kept up to date by this session (enabled and consistent). */
    uint64_t *table;   /* Host order, when the data is loaded. */
    uint8_t  *data;    /* Whole bitmap, table_size clusters, when loaded. */
    uint64_t  bits;    /* Granules covered, for the current size. */
    uint8_t  *dirty;   /* One byte per data cluster changed since it was written. */
    /* While a new directory is being written. */
    int rewrite;   /* Store the data in fresh clusters. */
    int old_index; /* Position in the current directory; -1 for a new bitmap. */
} qcow2_bitmap_t;

#define BITMAP_IN_USE       (1u << 0)
#define BITMAP_AUTO         (1u << 1)
#define BITMAP_EXTRA_COMPAT (1u << 2)

struct qcow2_t {
    FILE *fp;
    char *path;
    int   read_only;
    int   ro_reason;
    int   safe_writes;

    uint32_t version;
    uint32_t cluster_bits;
    uint32_t cluster_size;
    uint32_t l2_bits;
    uint32_t l2_entry_bytes;
    int      extl2;
    uint32_t sc_bits; /* log2 of the subcluster size. */
    uint32_t sc_full; /* Mask of all subclusters. */
    uint64_t size;
    uint32_t header_length;
    uint64_t incompatible;
    uint64_t compatible;
    uint64_t autoclear;
    uint8_t  compression_type;

    uint32_t          nb_snapshots;
    uint64_t          snapshots_offset;
    uint64_t          snapshots_size;
    qcow2_snapshot_t *snapshots;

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

    uint64_t free_hint; /* No free cluster lies below this offset. */
    uint64_t reserved_start[QCOW2_MAX_RESERVED];
    uint64_t reserved_end[QCOW2_MAX_RESERVED];
    int      reserved_count;
    uint64_t freed_start[QCOW2_MAX_FREED]; /* Freed, to be punched after the next sync. */
    uint64_t freed_end[QCOW2_MAX_FREED];
    int      freed_count;
    int      rc_depth;
    int      growing_rt;
    uint64_t comp_next; /* Where the next compressed extent may start; 0: new cluster. */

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
    char    *backing_format;
    int      backing_type;
    int      backing_missing; /* Named but not opened (skip_backing). */
    qcow2_t *backing;
    FILE    *backing_fp;
    void    *backing_vhd;
    uint64_t backing_size;

    char *data_name;
    char *data_path;
    FILE *data_fp;
    int   data_raw;

    int             has_bitmaps_ext;
    int             stale_bitmaps_ext; /* Present, but not vouched for by the autoclear bit: ignored. */
    uint32_t        nb_bitmaps;
    uint64_t        bitmap_dir_offset;
    uint64_t        bitmap_dir_size;
    qcow2_bitmap_t *bitmaps;
    int             bitmaps_tracked;

    qcow2_open_options_t options;
};

/* Byte order. */
uint16_t qcow2_be16(const uint8_t *p);
uint32_t qcow2_be32(const uint8_t *p);
uint64_t qcow2_be64(const uint8_t *p);
void     qcow2_put_be16(uint8_t *p, uint16_t v);
void     qcow2_put_be32(uint8_t *p, uint32_t v);
void     qcow2_put_be64(uint8_t *p, uint64_t v);
uint64_t qcow2_div_round_up(uint64_t value, uint64_t divisor);
char    *qcow2_strdup(const char *s);

/* Allocations sized from image metadata; NULL above QCOW2_MAX_ALLOC. */
void    *qcow2_malloc(uint64_t size);
void    *qcow2_calloc(uint64_t count, uint64_t size);

/* Host files. */
int     qcow2_file_read(FILE *fp, uint64_t offset, void *buffer, size_t length);
int     qcow2_file_write(FILE *fp, uint64_t offset, const void *buffer, size_t length);
int     qcow2_file_write_zeroes(FILE *fp, uint64_t offset, uint64_t length);
int64_t qcow2_file_length(FILE *fp);
int     qcow2_file_sync(FILE *fp);
void    qcow2_file_punch(FILE *fp, uint64_t offset, uint64_t length);
int     qcow2_file_make_sparse(FILE *fp);
int     qcow2_file_truncate(FILE *fp, uint64_t length);
int     qcow2_q_write(qcow2_t *q, uint64_t offset, const void *buffer, size_t length);
int     qcow2_q_flush(qcow2_t *q);
int     qcow2_barrier(qcow2_t *q);
int     qcow2_punch_freed(qcow2_t *q);
void    qcow2_forget_freed(qcow2_t *q);
int     qcow2_load_table(qcow2_t *q, uint64_t offset, uint64_t entries, uint64_t **table);
int     qcow2_write_table(qcow2_t *q, uint64_t offset, const uint64_t *table, uint64_t entries, uint64_t clusters);

/* Metadata caches. */
void qcow2_cache_free(qcow2_cache_t *c);
void qcow2_cache_drop(qcow2_cache_t *c, uint64_t offset);
void qcow2_cache_clear(qcow2_cache_t *c);
int  qcow2_cache_get(qcow2_t *q, qcow2_cache_t *c, uint64_t offset, uint8_t **table);

/* Reference counts. */
uint64_t qcow2_rb_get(const qcow2_t *q, const uint8_t *rb, uint64_t i);
void     qcow2_rb_set(const qcow2_t *q, uint8_t *rb, uint64_t i, uint64_t value);
int      qcow2_get_refcount(qcow2_t *q, uint64_t host, uint64_t *refcount);
int      qcow2_update_refcount(qcow2_t *q, uint64_t host, int delta);
int      qcow2_alloc_clusters(qcow2_t *q, uint64_t count, uint64_t *offset);
int      qcow2_free_clusters(qcow2_t *q, uint64_t offset, uint64_t count);

/* Mapping. */
int  qcow2_decode(const qcow2_t *q, uint64_t entry, uint64_t bitmap, qcow2_cluster_t *c);
void qcow2_compressed_extent(const qcow2_t *q, uint64_t entry, uint64_t *offset, uint64_t *sectors);
int  qcow2_free_compressed(qcow2_t *q, uint64_t entry);
int  qcow2_l2_read_entry(const qcow2_t *q, const uint8_t *table, uint64_t idx, uint64_t *entry, uint64_t *bitmap);
int  qcow2_read_raw(qcow2_t *q, uint64_t offset, void *buffer, size_t length); /* Ignores dirty tracking. */
int  qcow2_write_l1(qcow2_t *q);
int  qcow2_lookup(qcow2_t *q, uint64_t guest, qcow2_cluster_t *c);
int  qcow2_set_l2(qcow2_t *q, uint64_t l2_off, uint64_t idx, uint64_t entry, uint64_t bitmap);
int  qcow2_set_mapping(qcow2_t *q, uint64_t guest, const qcow2_cluster_t *c);
int  qcow2_release_host(qcow2_t *q, const qcow2_cluster_t *c);
int  qcow2_data_read(qcow2_t *q, uint64_t host, uint64_t guest, uint8_t *buffer, size_t length);
int  qcow2_data_write(qcow2_t *q, uint64_t host, uint64_t guest, const uint8_t *data, size_t length);
int  qcow2_try_compress(qcow2_t *q, uint64_t offset, const void *buffer, size_t length, int *stored);
int  qcow2_write_size_l1(qcow2_t *q, uint64_t size, uint32_t l1_size, uint64_t l1_offset);
int  qcow2_trim_file(qcow2_t *q);

/* Errors found while writing mark the image corrupt; failed writes stop
   further writes. */
int qcow2_check_corrupt(qcow2_t *q, int ret, const char *what);

/* qcow2_open.c */
void        qcow2_free(qcow2_t *q);
int         qcow2_open_backing(qcow2_t *q, const char *name, const char *format, int depth);
void        qcow2_close_backing(qcow2_t *q);
int         qcow2_backing_read(qcow2_t *q, uint64_t guest, uint8_t *buffer, size_t length);
uint64_t    qcow2_backing_size(const qcow2_t *q);
char       *qcow2_resolve_relative(const char *base, const char *name);
const char *qcow2_backing_file_name(const char *name);
int         qcow2_write_header_extensions(qcow2_t *q, const char *backing_name, const char *backing_format);

/* qcow2_meta.c */
int  qcow2_snapshots_load(qcow2_t *q);
int  qcow2_snapshots_record_sizes(qcow2_t *q);
void qcow2_snapshots_free(qcow2_t *q);
int  qcow2_rebuild_if_dirty(qcow2_t *q);
int  qcow2_switch_snapshot_table(qcow2_t *q, qcow2_snapshot_t *snaps, uint32_t count);
int  qcow2_set_dirty(qcow2_t *q, int dirty);

/* qcow2_bitmap.c */
int  qcow2_bitmaps_load(qcow2_t *q, const uint8_t *ext, uint32_t length);
int  qcow2_bitmaps_start(qcow2_t *q);
void qcow2_bitmaps_mark(qcow2_t *q, uint64_t offset, uint64_t length);
int  qcow2_bitmaps_store(qcow2_t *q);
void qcow2_bitmaps_free(qcow2_t *q);
int  qcow2_bitmaps_resizable(const qcow2_t *q);
int  qcow2_bitmaps_resize(qcow2_t *q, uint64_t old_size);
int  qcow2_bitmaps_relocate(qcow2_t *q);
/* The bitmaps extension as it should be stored now: 0 to drop it, 1 to
   write ext (24 bytes), -1 to keep the stored one as it is. */
int qcow2_bitmaps_extension(const qcow2_t *q, uint8_t *ext);

#ifdef IS_TEST
/* Test hooks: fail every metadata or data write after this many more
   (-1: never); count the sync points (qcow2_file_sync()), and the hole punches,
   in all and while a write was not yet synced. */
extern int qcow2_test_writes_left;
extern int qcow2_test_syncs;
extern int qcow2_test_punches;
extern int qcow2_test_unsynced_punches;
#endif

#ifdef ENABLE_QCOW2_LOG
void qcow2_log(const char *fmt, ...);
#else
#    define qcow2_log(fmt, ...)
#endif

#endif /*EMU_QCOW2_INTERNAL_H*/
