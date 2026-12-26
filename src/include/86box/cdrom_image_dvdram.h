/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          DVD-RAM disc image handling module header.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#ifndef CDROM_IMAGE_DVDRAM_H
#define CDROM_IMAGE_DVDRAM_H

/* Opens a DVD-RAM image (see cdrom_image_is_dvdram()) in the drive; NULL on failure. */
extern void *dvdram_image_open(cdrom_t *dev, const char *path);

#endif /*CDROM_IMAGE_DVDRAM_H*/
