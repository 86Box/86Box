/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Zilog Z80 SIO serial controller (also made as the UA 8560 D).
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#ifndef EMU_Z80SIO_H
#define EMU_Z80SIO_H

#include <86box/serial.h>

#define Z80SIO_CH_A 0
#define Z80SIO_CH_B 1

typedef struct z80sio_t z80sio_t;

/* The chip has no ports of its own: a board adds z80sio_device, decodes the
   addresses and calls the functions below. int_cb gets the level of the
   interrupt output, 1 = active. */
extern const device_t z80sio_device;

extern void    z80sio_set_int_callback(z80sio_t *dev, void (*int_cb)(void *priv, int level), void *priv);
extern uint8_t z80sio_read(z80sio_t *dev, int ch, int control);
extern void    z80sio_write(z80sio_t *dev, int ch, int control, uint8_t val);
/* Interrupt acknowledge cycle; returns the vector, FFh without a request. */
extern uint8_t z80sio_iack(z80sio_t *dev);
extern void    z80sio_reset(z80sio_t *dev);

/* TxC and RxC of a channel in Hz, 0 = stopped. */
extern void z80sio_set_clock(z80sio_t *dev, int ch, double hz);
/* Connects TxD to RxD, RTS to CTS and DTR to DSR outside the chip and cuts
   the channels off from what is attached to them. DCD and RI then come from
   lines (CHAR_COM_DCD, CHAR_COM_RI). */
extern void z80sio_set_loopback(z80sio_t *dev, int on, uint32_t lines_a, uint32_t lines_b);
/* The modem inputs of a channel as CHAR_COM_* bits. The chip has no pins for
   DSR and RI, but the board may need them. */
extern uint32_t z80sio_get_modem(z80sio_t *dev, int ch);

extern serial_endpoint_t *z80sio_endpoint(z80sio_t *dev, int ch);

#endif /*EMU_Z80SIO_H*/
