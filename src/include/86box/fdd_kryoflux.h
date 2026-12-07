/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for KryoFlux raw stream images.
 *
 * Authors: 86Box Contributors
 */
#ifndef EMU_FLOPPY_KRYOFLUX_H
#define EMU_FLOPPY_KRYOFLUX_H

extern void kryoflux_load(void *priv, char *fn);
extern void kryoflux_close(void *priv);

extern int kryoflux_convert_to_86f(const char *kf_path, const char *d86f_path);

#endif /* EMU_FLOPPY_KRYOFLUX_H */
