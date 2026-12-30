/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ymfm YM2164 (OPP) bridge for the IBM Music Feature Card.
 */
#ifndef SOUND_IMFC_OPP_H
#define SOUND_IMFC_OPP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct imfc_opp_t imfc_opp_t;

extern imfc_opp_t *imfc_opp_create(uint32_t clock, void (*irq_cb)(void *priv, int level), void *priv);
extern void        imfc_opp_destroy(imfc_opp_t *opp);
extern void        imfc_opp_reset(imfc_opp_t *opp);
extern uint8_t     imfc_opp_read(imfc_opp_t *opp, uint32_t addr);
extern void        imfc_opp_write(imfc_opp_t *opp, uint32_t addr, uint8_t data);
extern void        imfc_opp_generate(imfc_opp_t *opp, int32_t *buf, uint32_t frames);
extern void        imfc_opp_set_clock(imfc_opp_t *opp, const int *clock_ptr);

#ifdef __cplusplus
}
#endif

#endif /* SOUND_IMFC_OPP_H */
