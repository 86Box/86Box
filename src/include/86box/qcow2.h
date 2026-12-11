/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the QCOW2 disk image backend.
 *
 *          See doc/specifications/qcow2-disk-images.md for what is
 *          supported and how.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#ifndef EMU_QCOW2_H
#define EMU_QCOW2_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QCOW2_DEFAULT_CLUSTER_SIZE 65536u
#define QCOW2_MIN_CLUSTER_SIZE     512u
#define QCOW2_MAX_CLUSTER_SIZE     2097152u
#define QCOW2_MAX_PASSPHRASE       512u

typedef enum qcow2_result_t {
    QCOW2_OK                = 0,
    QCOW2_ERR_INVALID_PARAM = -1,
    QCOW2_ERR_OPEN          = -2,
    QCOW2_ERR_IO            = -3,
    QCOW2_ERR_NOT_QCOW2     = -4,
    QCOW2_ERR_UNSUPPORTED   = -5, /* Valid image using a feature that is not implemented. */
    QCOW2_ERR_CORRUPT       = -6, /* Metadata that violates the format specification. */
    QCOW2_ERR_NO_MEMORY     = -7,
    QCOW2_ERR_READ_ONLY     = -8,
    QCOW2_ERR_RANGE         = -9,
    QCOW2_ERR_BACKING       = -10,
    QCOW2_ERR_EXISTS        = -11,
    QCOW2_ERR_TOO_LARGE     = -12,
    QCOW2_ERR_PASSPHRASE    = -13, /* No passphrase, or a wrong one, for an encrypted image. */
    QCOW2_ERR_DATA_FILE     = -14, /* The external data file is missing or was not allowed. */
    QCOW2_ERR_NOT_FOUND     = -15  /* No snapshot with that ID or name. */
} qcow2_result_t;

/* Why an image is read-only; a bit mask, 0 when the image is writable. */
#define QCOW2_RO_REQUESTED 0x01 /* The caller asked for read-only access. */
#define QCOW2_RO_CORRUPT   0x02 /* The image carries the corrupt bit, or corruption was found. */
#define QCOW2_RO_DIRTY     0x04 /* Stale reference counts (dirty bit) that could not be repaired. */
#define QCOW2_RO_IO_ERROR  0x08 /* A metadata update failed; nothing more is written. */

typedef struct qcow2_t qcow2_t;

/* Questions an open may need to ask. Each callback may be NULL. */
typedef struct qcow2_open_options_t {
    int read_only;
    /* Flush and sync between the steps of every allocating write, so that
       a host crash cannot reorder them. Slower. */
    int safe_writes;
    /* Fills buffer with the passphrase of an encrypted image (the image
       itself or a backing file) and returns its length, or -1 to give up. */
    int (*get_passphrase)(void *opaque, const char *image_path, char *buffer, size_t size);
    /* The image's external data file is outside the image's directory:
       return nonzero to allow opening it read-write. */
    int (*allow_data_file)(void *opaque, const char *image_path, const char *data_file_path);
    void *opaque;
    /* Open without the backing file, e.g. to relink an image whose backing
       file moved. Guest I/O that needs backing data then fails. */
    int skip_backing;
} qcow2_open_options_t;

typedef struct qcow2_create_params_t {
    const char *path;
    /* Virtual size in bytes, a multiple of 512. With a backing file, 0
       takes the size of the backing file. */
    uint64_t size;
    /* Power of two from 512 bytes to 2 MiB; 0 selects 64 KiB. */
    uint32_t cluster_size;
    /* Stored in the image as given. A relative name is resolved against
       the directory of the new image, as it is when the image is opened. */
    const char *backing_file;
    /* Fail with QCOW2_ERR_EXISTS instead of replacing an existing file. */
    int exclusive;
    /* 0 or 3: version 3; 2: version 2, for very old readers. */
    int version;
    /* Allocate every L2 table up front. */
    int preallocate_metadata;
    /* Subclusters (version 3, clusters of at least 16 KiB). */
    int extended_l2;
    /* 0: deflate, 1: zstd (version 3). */
    int compression_type;
    /* Reference count width in bits, a power of two from 1 to 64; 0
       selects 16. Version 2 images always use 16. */
    int refcount_bits;
} qcow2_create_params_t;

typedef struct qcow2_info_t {
    int         version;
    uint64_t    size;
    uint32_t    cluster_size;
    int         refcount_bits;
    int         extended_l2;
    int         compression_type;
    uint32_t    snapshots;
    uint32_t    bitmaps;      /* Persistent dirty bitmaps. */
    int         bitmaps_kept; /* 1 when this session keeps them up to date. */
    const char *encryption;   /* NULL, "aes" or a LUKS cipher description. */
    const char *data_file;    /* Resolved path of the external data file, or NULL. */
    int         data_file_raw;
    const char *backing_name;   /* As stored, or NULL. */
    const char *backing_path;   /* Resolved, or NULL. */
    const char *backing_format; /* "qcow2", "raw", "vpc" or NULL. */
    uint64_t    file_size;      /* Bytes allocated by the image file itself. */
} qcow2_info_t;

typedef struct qcow2_snapshot_info_t {
    char     id[128];
    char     name[1024];
    uint64_t date_sec;
    uint32_t date_nsec;
    uint64_t vm_state_size;
    uint64_t disk_size;
} qcow2_snapshot_info_t;

typedef struct qcow2_check_result_t {
    uint64_t corruptions; /* Reference counts too low, bad pointers, overlaps. */
    uint64_t leaks;       /* Reference counts too high. */
    uint64_t clusters;    /* Host clusters examined. */
} qcow2_check_result_t;

/* Returns 1 if the stream at its current position starts a QCOW2 header
   (any version); restores the position. */
extern int qcow2_check_signature(FILE *fp);
/* Returns 1 if the file at path starts with a QCOW2 header. */
extern int qcow2_file_is_qcow2(const char *path);

extern qcow2_t *qcow2_open(const char *path, int read_only, int *error);
extern qcow2_t *qcow2_open_ex(const char *path, const qcow2_open_options_t *options, int *error);
extern void     qcow2_close(qcow2_t *q);
/* Hands buffered writes to the operating system. */
extern int qcow2_flush(qcow2_t *q);
/* Flushes and waits until the writes reach stable storage. */
extern int qcow2_sync(qcow2_t *q);
/* The same for any stdio stream; used for the other image formats. */
extern int qcow2_sync_stream(FILE *fp);

extern uint64_t qcow2_get_size(const qcow2_t *q);
extern uint32_t qcow2_get_cluster_size(const qcow2_t *q);
extern int      qcow2_get_version(const qcow2_t *q);
extern uint32_t qcow2_get_snapshot_count(const qcow2_t *q);
extern int      qcow2_get_read_only_reason(const qcow2_t *q);
/* The backing file as stored in the image, or NULL if there is none. */
extern const char *qcow2_get_backing_name(const qcow2_t *q);
/* The backing file resolved against the image's directory, or NULL. */
extern const char *qcow2_get_backing_path(const qcow2_t *q);
/* The backing image if it is QCOW2, to walk the chain; NULL otherwise. */
extern qcow2_t *qcow2_get_backing(const qcow2_t *q);
extern void     qcow2_get_info(const qcow2_t *q, qcow2_info_t *info);

/* Byte-addressed guest I/O. The range must lie within the virtual size. */
extern int qcow2_read(qcow2_t *q, uint64_t offset, void *buffer, size_t length);
extern int qcow2_write(qcow2_t *q, uint64_t offset, const void *buffer, size_t length);
extern int qcow2_write_zeroes(qcow2_t *q, uint64_t offset, uint64_t length);
/* Releases the clusters (or subclusters) wholly inside the range. They
   then read as zeroes, or from the backing file in version 2 images. */
extern int qcow2_discard(qcow2_t *q, uint64_t offset, uint64_t length);
/* Stores one cluster compressed; offset is cluster aligned and length is
   the cluster size, or less for the last cluster of the image. Data that
   does not compress is stored as a normal cluster. */
extern int qcow2_write_compressed(qcow2_t *q, uint64_t offset, const void *buffer, size_t length);

/* Changes the virtual size. Shrinking discards the data past the new end. */
extern int qcow2_grow(qcow2_t *q, uint64_t new_size);
extern int qcow2_shrink(qcow2_t *q, uint64_t new_size);

/* Internal snapshots. Reverting changes the disk contents and possibly
   its size under the guest. id_or_name matches the ID first. */
extern int qcow2_snapshot_count(const qcow2_t *q);
extern int qcow2_snapshot_get(const qcow2_t *q, int index, qcow2_snapshot_info_t *info);
extern int qcow2_snapshot_create(qcow2_t *q, const char *name);
extern int qcow2_snapshot_revert(qcow2_t *q, const char *id_or_name);
extern int qcow2_snapshot_delete(qcow2_t *q, const char *id_or_name);

/* Persistent dirty bitmaps, as 'qemu-img bitmap' manages them. An enabled
   bitmap records every write while the image is open in 86Box. */
typedef struct qcow2_bitmap_info_t {
    char     name[1024];
    uint64_t granularity; /* Guest bytes per bit. */
    int      enabled;     /* Records writes (QEMU's "auto" flag). */
    int      in_use;      /* Left inconsistent by a program that did not save it. */
    int      foreign;     /* Of a kind this backend does not understand; kept as it is. */
    uint64_t dirty_bytes; /* Guest bytes marked as written; UINT64_MAX if unknown. */
} qcow2_bitmap_info_t;

extern int qcow2_bitmap_count(const qcow2_t *q);
extern int qcow2_bitmap_get(qcow2_t *q, int index, qcow2_bitmap_info_t *info);
/* granularity 0 selects the cluster size. */
extern int qcow2_bitmap_add(qcow2_t *q, const char *name, uint64_t granularity, int enabled);
extern int qcow2_bitmap_remove(qcow2_t *q, const char *name);
extern int qcow2_bitmap_enable(qcow2_t *q, const char *name, int enabled);
extern int qcow2_bitmap_clear(qcow2_t *q, const char *name);
/* Adds the bits of source to target; granularities may differ. */
extern int qcow2_bitmap_merge(qcow2_t *q, const char *target, const char *source);

/* Compares every reference count with the references found, as
   'qemu-img check' does. With repair, rebuilds the reference counts of a
   writable image when they differ. */
extern int qcow2_check(qcow2_t *q, int repair, qcow2_check_result_t *result);

/* Makes the image file as small as its contents allow: clusters that hold
   only zeroes are released, clusters are optionally stored compressed, and
   clusters at the end of the file are moved into free space nearer its
   start so that the file can be truncated. The guest sees the same data.
   An interruption leaves the image dirty; the next writable open repairs
   it. */
typedef struct qcow2_compact_options_t {
    /* Also store clusters compressed where that saves space; not done for
       encrypted images or images with an external data file. */
    int compress;
    /* Called with 0 to 100; return nonzero to stop early. What was done
       until then stays done. */
    int (*progress)(void *opaque, int percent);
    void *opaque;
} qcow2_compact_options_t;

typedef struct qcow2_compact_result_t {
    uint64_t file_size_before;
    uint64_t file_size_after;
    uint64_t zero_clusters;       /* Released because they held only zeroes. */
    uint64_t compressed_clusters; /* Now stored compressed. */
    uint64_t moved_clusters;      /* Moved towards the start of the file. */
    int      stopped;             /* The progress callback stopped it. */
} qcow2_compact_result_t;

extern int qcow2_compact(qcow2_t *q, const qcow2_compact_options_t *options, qcow2_compact_result_t *result);

/* Writes every cluster the image maps into its backing image, then empties
   the image. The backing image must be writable. */
extern int qcow2_commit(qcow2_t *q);
/* Points the image at another backing file (format NULL to probe it).
   name NULL or empty removes the backing file; the image must then hold
   all its data. The new backing file is opened before the header changes. */
extern int qcow2_set_backing(qcow2_t *q, const char *name, const char *format);

extern int         qcow2_create(const qcow2_create_params_t *params);
extern const char *qcow2_strerror(int error);

#ifdef __cplusplus
}
#endif

#endif /*EMU_QCOW2_H*/
