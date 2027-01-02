/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Positioned I/O on raw disk image files, and opening them locked.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/plat.h>
#include "minivhd/minivhd.h"
#include "minivhd/internal.h"

int
hdd_file_pread(FILE *f, void *buf, size_t len, uint64_t off)
{
    return (mvhd_pread(f, buf, len, (int64_t) off) == (int64_t) len) ? 0 : -1;
}

int
hdd_file_pwrite(FILE *f, const void *buf, size_t len, uint64_t off)
{
    return (mvhd_pwrite(f, buf, len, (int64_t) off) == (int64_t) len) ? 0 : -1;
}

/* Open a disk image and lock it until it is closed: alone if the mode can write,
   together with other readers if not. Returns NULL with *in_use set if another
   program has it. */
FILE *
hdd_file_open_locked(const char *path, const char *mode, int *in_use)
{
    FILE *f;

#ifdef _WIN32
    int err = 0;

    f       = mvhd_fopen_locked(path, mode, &err);
    *in_use = (f == NULL) && (err == MVHD_ERR_IN_USE);
#else
    /* plat_fopen() knows where a relative path starts. */
    f       = plat_fopen(path, mode);
    *in_use = (f != NULL) && !mvhd_lock_file(f, strchr(mode, '+') != NULL);
    if (*in_use) {
        fclose(f);
        f     = NULL;
        errno = EWOULDBLOCK;
    }
#endif
    return f;
}
