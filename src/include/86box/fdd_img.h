/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the raw sector-based floppy image format,
 *          as well as the Japanese FDI, CopyQM, and FDF formats.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2016-2018 Miran Grca.
 *          Copyright 2018 Fred N. van Kempen.
 */
#ifndef EMU_FLOPPY_IMG_H
#define EMU_FLOPPY_IMG_H

extern void img_load_raw_device(void *priv, const char *device_path);

struct disk_size_t;
extern int img_load_ram(void *priv, uint8_t *data, const struct disk_size_t *format);
extern void img_load(void *priv, char *fn);
extern void img_close(void *priv);

#define IMG_RATE_CLASS_500K_360RPM 3
extern int img_max_sectors_per_track(int sector_size, int rate_class);

#endif /*EMU_FLOPPY_IMG_H*/
