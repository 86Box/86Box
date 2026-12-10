/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the PCE Raw Image (PRI) floppy format.
 *
 * Authors: Hampa Hug <hampa@hampa.ch> (PCE)
 *          86Box Contributors
 */
#ifndef EMU_FLOPPY_PRI_H
#define EMU_FLOPPY_PRI_H

extern void pri_load(void *priv, char *fn);
extern void pri_close(void *priv);

struct disk_size_t;
extern int pri_create(const char *fn, const uint8_t *data, const struct disk_size_t *ds);

#endif /* EMU_FLOPPY_PRI_H */
