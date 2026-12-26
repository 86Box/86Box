/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AC'97 softmodem backend (DTMF decoding, regional line tones,
 *          in-tree v90modem DSP, and shared serial-modem data layer).
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */
#ifndef EMU_MODEM_SOFTMODEM_H
#define EMU_MODEM_SOFTMODEM_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct modem_softmodem_t modem_softmodem_t;

typedef void (*softmodem_gpi_cb_t)(void *priv, uint16_t gpi);

modem_softmodem_t *softmodem_init(softmodem_gpi_cb_t gpi_cb, void *gpi_priv);
void               softmodem_close(modem_softmodem_t *sm);
void               softmodem_reset(modem_softmodem_t *sm);

/* Called when the codec sample rate (reg 0x40) changes. */
void softmodem_set_rate(modem_softmodem_t *sm, uint32_t rate);

/* Called when codec GPO (reg 0x54 / Slot 12) changes (bit 0 = Line1 OH). */
void softmodem_set_gpo(modem_softmodem_t *sm, uint16_t gpo);

/* For the Courier, whose dialing is decoded elsewhere: goes off hook and calls number, or
   answers if it was ringing. internet is the local IP connection. port_speed is that of the
   Courier's serial port. */
void softmodem_call(modem_softmodem_t *sm, const char *number, bool internet, uint32_t port_speed);

/* Data that does not go over the telephone line. Whether a call is through to where its
   data goes; no data to be sent over the line, from when it is; and that data, for both
   of which the result is how much was moved. */
bool softmodem_online(const modem_softmodem_t *sm);
void softmodem_hold(modem_softmodem_t *sm, bool hold);
int  softmodem_data_read(modem_softmodem_t *sm, uint8_t *data, int len);
int  softmodem_data_write(modem_softmodem_t *sm, const uint8_t *data, int len);

/* Exchange one linear 16-bit PCM sample at the codec's current sample rate.
   tx_sample: sample from guest softmodem DAC (Slot 5 out).
   *rx_sample: sample to guest softmodem ADC (Slot 5 in). */
void softmodem_sample(modem_softmodem_t *sm, int16_t tx_sample,
                      int16_t *rx_sample);

#ifdef EMU_DEVICE_H
extern const device_config_t softmodem_config[];
#endif

#ifdef __cplusplus
}
#endif

#endif /* EMU_MODEM_SOFTMODEM_H */
