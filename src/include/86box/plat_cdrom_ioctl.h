/*
 * 86Box        A hypervisor and IBM PC system emulator that specializes in
 *              running old operating systems and software designed for IBM
 *              PC systems and compatibles from 1981 through fairly recent
 *              system designs based on the PCI bus.
 *
 *              This file is part of the 86Box distribution.
 *
 *              Definitions for platform specific serial to host passthrough.
 *
 * Authors:     Andreas J. Reichel <webmaster@6th-dimension.com>,
 *              Jasmine Iwanek <jasmine@iwanek.co.uk>
 *
 *              Copyright 2021      Andreas J. Reichel.
 *              Copyright 2021-2022 Jasmine Iwanek.
 */
#ifndef PLAT_CDROM_IOCTL_H
#define PLAT_CDROM_IOCTL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern void *   ioctl_open(cdrom_t *dev, const char *drv);

#ifdef __APPLE__
typedef struct ioctl_host_drive_t {
    char path[1024]; /* ioctl://optical/... */
    char name[256];  /* Vendor and product, for display */
} ioctl_host_drive_t;

/* Returns the number of drives written to the list. */
extern int  ioctl_get_host_drives(ioctl_host_drive_t *list, int max);

/* Decodes the display name. Works when the drive is not connected. */
extern void ioctl_get_drive_name(const char *path, char *name, size_t len);
#endif

#ifdef __cplusplus
}
#endif

#endif /* PLAT_CDROM_IOCTL_H */
