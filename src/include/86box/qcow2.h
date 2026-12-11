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
 *          See doc/specifications/qcow2-disk-images.md for what is and
 *          is not supported.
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
    QCOW2_ERR_TOO_LARGE     = -12
} qcow2_result_t;

/* Why an image is read-only; a bit mask, 0 when the image is writable. */
#define QCOW2_RO_REQUESTED 0x01 /* The caller asked for read-only access. */
#define QCOW2_RO_CORRUPT   0x02 /* The image carries the corrupt bit. */
#define QCOW2_RO_DIRTY     0x04 /* The image carries the dirty bit (lazy refcounts). */

typedef struct qcow2_t qcow2_t;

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
} qcow2_create_params_t;

/* Returns 1 if the stream at its current position starts a QCOW2 header
   (any version); restores the position. */
extern int qcow2_check_signature(FILE *fp);
/* Returns 1 if the file at path starts with a QCOW2 header. */
extern int qcow2_file_is_qcow2(const char *path);

extern qcow2_t *qcow2_open(const char *path, int read_only, int *error);
extern void     qcow2_close(qcow2_t *q);
extern int      qcow2_flush(qcow2_t *q);

extern uint64_t    qcow2_get_size(const qcow2_t *q);
extern uint32_t    qcow2_get_cluster_size(const qcow2_t *q);
extern int         qcow2_get_version(const qcow2_t *q);
extern uint32_t    qcow2_get_snapshot_count(const qcow2_t *q);
extern int         qcow2_get_read_only_reason(const qcow2_t *q);
/* The backing file as stored in the image, or NULL if there is none. */
extern const char *qcow2_get_backing_name(const qcow2_t *q);
/* The backing file resolved against the image's directory, or NULL. */
extern const char *qcow2_get_backing_path(const qcow2_t *q);

/* Byte-addressed guest I/O. The range must lie within the virtual size. */
extern int qcow2_read(qcow2_t *q, uint64_t offset, void *buffer, size_t length);
extern int qcow2_write(qcow2_t *q, uint64_t offset, const void *buffer, size_t length);
extern int qcow2_write_zeroes(qcow2_t *q, uint64_t offset, uint64_t length);

/* Grows the virtual size; shrinking is not supported. */
extern int qcow2_grow(qcow2_t *q, uint64_t new_size);

extern int         qcow2_create(const qcow2_create_params_t *params);
extern const char *qcow2_strerror(int error);

#ifdef __cplusplus
}
#endif

#endif /*EMU_QCOW2_H*/
