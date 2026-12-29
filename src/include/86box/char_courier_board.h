/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the built-in Courier modem.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#ifndef EMU_CHAR_COURIER_BOARD_H
#define EMU_CHAR_COURIER_BOARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct courier_board_t courier_board_t;

/* The telephone line of a modem: an exchange that all modems of this machine share,
   and what is behind it. */
typedef struct {
    const char *number;   /* its own */
    const char *internet; /* the one that is answered by the software modem's internet
                             connection, or NULL for no calls to the software modem; the
                             current device's configuration has the rest of what
                             softmodem_init() needs */
    int         direct;   /* saves time on the host: the modem sleeps while it has nothing
                             to do, and once a call has connected, its data does not go
                             through the modems */
    int         others;   /* COURIER_OTHERS_*, the machines whose modems can be called */
    int         russian;  /* the exchange says who calls when the modem asks for it, not
                             between the rings, and sounds as in Russia */
    const char *hosts;    /* the addresses of other computers to look for them on */
    /* The account with a SIP server that other numbers go to; NULL if there is none. */
    const char *sip_server; /* host or host:port */
    const char *sip_user;   /* empty for a call without registration */
    const char *sip_password;
    int         sip_port;   /* this end's, 0 for any */
    int         sip_alaw;   /* asks for A-law first */
} courier_line_t;

enum {
    COURIER_OTHERS_NONE = 0,
    COURIER_OTHERS_HERE,   /* on this computer */
    COURIER_OTHERS_NETWORK /* on hosts too, and any that know this one */
};

/* Starts a modem. firmware is the file with its flash. Its settings are kept in the NVR
   file nvr_name. cable is that to a cellular telephone, which the line then is, as the library
   has them, or 0. line is NULL if it has none. NULL if the ROMs are not there. */
extern courier_board_t *courier_board_open(const char *firmware, const char *nvr_name, int internal,
                                           unsigned switches, int cable, const courier_line_t *line);
extern void             courier_board_close(courier_board_t *board);

/* The flash that a modem would start with: the file firmware, or what the modem made of it
   with an update, which is kept beside its settings. Returns its size, 0 if it is not there
   or larger than size. */
extern size_t courier_board_firmware(const char *firmware, const char *nvr_name, uint8_t *rom, size_t size);

/* A millisecond of the machine's time has passed. Waits if the modem, which
   has a thread of its own, is too far behind. */
extern void courier_board_tick(courier_board_t *board);

/* How its account with the SIP server is, COURIER_ACCOUNT_* of char_courier.h. */
extern int courier_board_account(const courier_board_t *board);

/* The records of char_courier.c, in whole pairs. */
extern void   courier_board_send(courier_board_t *board, const uint8_t *records, size_t len);
/* unread is how many bytes of data the port still has from before. */
extern size_t courier_board_receive(courier_board_t *board, uint8_t *records, size_t len, size_t unread);

#ifdef __cplusplus
}
#endif

#endif /*EMU_CHAR_COURIER_BOARD_H*/
