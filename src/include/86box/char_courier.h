/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the CourierEmu modem link.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#ifndef EMU_CHAR_COURIER_H
#define EMU_CHAR_COURIER_H

#include <stdint.h>

#define COURIER_DEFAULT_HOST "127.0.0.1"
#define COURIER_DEFAULT_PORT 3368

/* The front panel, left to right. HS is left out: which output of the
   modem's board drives it is not known. */
enum {
    COURIER_LAMP_AA = 0, /* auto answer */
    COURIER_LAMP_CD,     /* carrier detect */
    COURIER_LAMP_OH,     /* off hook */
    COURIER_LAMP_RD,     /* received data */
    COURIER_LAMP_SD,     /* send data */
    COURIER_LAMP_TR,     /* data terminal ready */
    COURIER_LAMP_MR,     /* modem ready */
    COURIER_LAMP_RS,     /* request to send */
    COURIER_LAMP_CS,     /* clear to send */
    COURIER_LAMP_SYN,    /* synchronous mode */
    COURIER_LAMP_ARQ,    /* error control, or fax */
    COURIER_LAMP_MAX
};

/* Set while the modem on the other end of the link is there. */
#define COURIER_LAMPS_ONLINE 0x8000

#ifdef __cplusplus
extern "C" {
#endif

/* The lamps of the modem on a COM port, counting from 0, as a mask of
   1 << COURIER_LAMP_*; -1 if that port has no Courier. Any thread. RD and SD
   are cleared by the call, so that a short burst is seen once. */
extern int courier_lamps_take(int port);

#ifdef EMU_CHAR_H
/* Plugs a modem into a port that is not one of the user's COM ports. The
   port must outlive the link. */
extern void *courier_link_open(char_port_t *port, int instance, const char *host, int tcp_port);
extern void  courier_link_close(void *priv);
#endif

#ifdef __cplusplus
}
#endif

#endif /*EMU_CHAR_COURIER_H*/
