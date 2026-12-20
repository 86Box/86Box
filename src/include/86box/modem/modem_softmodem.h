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

/* Exchange one linear 16-bit PCM sample at the codec's current sample rate.
   tx_sample: sample from guest softmodem DAC (Slot 5 out).
   *rx_sample: sample to guest softmodem ADC (Slot 5 in).
   *monitor_audio: non-zero from off-hook until CONNECT (for host stereo monitor). */
void softmodem_sample(modem_softmodem_t *sm, int16_t tx_sample,
                      int16_t *rx_sample, int *monitor_audio);

#ifdef EMU_DEVICE_H
extern const device_config_t softmodem_config[];
#endif

#ifdef __cplusplus
}
#endif

#endif /* EMU_MODEM_SOFTMODEM_H */
