/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the PCE Flux Image (PFI) floppy format, the
 *          shared flux decoder and the internal PFI-to-86F converter.
 *
 * Authors: Hampa Hug <hampa@hampa.ch> (PCE)
 *          86Box Contributors
 */
#ifndef EMU_FLOPPY_PFI_H
#define EMU_FLOPPY_PFI_H

#include <stdint.h>
#include <stdio.h>

#define PFI_MAX_CYL  256
#define PFI_MAX_HEAD 2

/* One track's flux: pulse lengths and index times, both in clock ticks. */
typedef struct pfi_raw_trk_t pfi_raw_trk_t;

extern void pfi_raw_set_clock(pfi_raw_trk_t *trk, uint32_t clock);
extern int  pfi_raw_add_pulse(pfi_raw_trk_t *trk, uint32_t val);
extern int  pfi_raw_add_index(pfi_raw_trk_t *trk, uint32_t clk);

/* A flux image whose tracks are read on demand (KryoFlux, SuperCard Pro).
   fetch() fills in a track (clock, pulses, index times) and returns 0 on
   success. Tracks go through the same decoder as PFI. */
typedef struct pfi_flux_src_t {
    void   *priv;
    int    (*fetch)(void *priv, int cyl, int head, pfi_raw_trk_t *trk);
    void   (*close)(void *priv);
    uint8_t present[PFI_MAX_CYL][PFI_MAX_HEAD];
} pfi_flux_src_t;

extern void pfi_load(void *priv, char *fn);
extern void pfi_close(void *priv);

/* Both take over the source and close it when done or on failure. */
extern void pfi_flux_load(void *priv, char *fn, const pfi_flux_src_t *src);
extern int  pfi_flux_convert_fp_to_86f(const pfi_flux_src_t *src, FILE *d86f_fp);

extern int pfi_convert_fp_to_86f(FILE *pfi_fp, FILE *d86f_fp);
extern int pfi_convert_to_86f(const char *pfi_path, const char *d86f_path);

#endif /* EMU_FLOPPY_PFI_H */
