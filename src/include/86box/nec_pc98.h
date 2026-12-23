/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-98 system board memory decoding.
 */
#ifndef EMU_NEC_PC98_H
#define EMU_NEC_PC98_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nec_pc98_t nec_pc98_t;

void nec_pc98_attach_video(nec_pc98_t *d, void *video);
void *nec_pc98_get_video(const nec_pc98_t *d);
void nec_pc98_update_sound_switch(nec_pc98_t *d);

#ifdef __cplusplus
}
#endif

#endif /*EMU_NEC_PC98_H*/
