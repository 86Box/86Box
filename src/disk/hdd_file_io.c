/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Positioned I/O on raw disk image files.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <time.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/hdd.h>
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
