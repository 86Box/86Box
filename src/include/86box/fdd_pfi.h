/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the PCE Flux Image (PFI) floppy format and
 *          internal PFI-to-86F converter.
 *
 * Authors: Hampa Hug <hampa@hampa.ch> (PCE)
 *          86Box Contributors
 */
#ifndef EMU_FLOPPY_PFI_H
#define EMU_FLOPPY_PFI_H

#include <stdio.h>

extern void pfi_load(void *priv, char *fn);
extern void pfi_close(void *priv);

extern int pfi_convert_fp_to_86f(FILE *pfi_fp, FILE *d86f_fp);
extern int pfi_convert_to_86f(const char *pfi_path, const char *d86f_path);

#endif /* EMU_FLOPPY_PFI_H */
