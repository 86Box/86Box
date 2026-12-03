/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The video capture card a machine can have fitted (Settings > Display): one per machine, PCI.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_CAPTURE_H
#define EMU_VID_CAPTURE_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CAPTURE_CARD_NONE = 0,
    CAPTURE_CARD_BT848,  /* Brooktree Bt848 */
    CAPTURE_CARD_BT848A, /* Brooktree Bt848A */
    CAPTURE_CARD_BT849A, /* Brooktree Bt849A */
    CAPTURE_CARD_CX878A, /* Conexant Fusion 878A */
    CAPTURE_CARD_COUNT
};

extern int capture_card_type; /* (C) the fitted video capture card */

extern void        capture_card_reset(void);
extern const char *capture_card_get_internal_name(int card);
extern int         capture_card_get_from_internal_name(const char *str);
#ifdef EMU_DEVICE_H
extern const device_t *capture_card_get_device(int card);

extern const device_t bt848_device;
extern const device_t bt848a_device;
extern const device_t bt849a_device;
extern const device_t cx878a_device;
#endif

#ifdef __cplusplus
}
#endif

#endif /*EMU_VID_CAPTURE_H*/
