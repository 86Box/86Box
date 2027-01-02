/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef EMU_VID_PHILIPS_TUNER_H
#define EMU_VID_PHILIPS_TUNER_H

#include <stdbool.h>
#include <stdint.h>

struct video_input_consumer_t;
struct fm_radio_receiver_t;

typedef enum philips_tuner_model_t {
    PHILIPS_TUNER_AUTO       = 0, /* Generic capture cards follow the VM's video standard. */
    PHILIPS_TUNER_FI1216     = 1, /* Voodoo3 3500 PAL: B/G at 38.9 MHz IF, D/K at 40.125. */
    PHILIPS_TUNER_FM1236     = 2, /* FM1236: M/N TV and FM radio */
    PHILIPS_TUNER_FI1236     = 3, /* FI1236 MK2: M/N TV only, no FM */
    PHILIPS_TUNER_ALPS_TSBH1 = 4, /* Alps TSBH1 (S3 Live): M/N TV, bands 01h/02h/08h */
    PHILIPS_TUNER_FM1216     = 5  /* FM1216: B/G and D/K TV and FM radio */
} philips_tuner_model_t;

typedef struct philips_tuner_t philips_tuner_t;

/* An explicit FM1216 or FM1236 model always has an FM receiver; FI models
   never do, regardless of fm_radio. fm_radio fits one to an automatic tuner
   when the card has it. */
philips_tuner_t *philips_tuner_init(void *bus, uint8_t addr, philips_tuner_model_t model,
                                   struct video_input_consumer_t *source, bool fm_radio);
/* Whether an explicit tuner model has FM radio hardware. */
bool             philips_tuner_model_has_fm(philips_tuner_model_t model);
void philips_tuner_close(philips_tuner_t *tuner);
void philips_tuner_reset(philips_tuner_t *tuner);

/* Whether the PLL and RF input are set to receive one of the VM's virtual TV
   stations (tv_station.h). */
bool philips_tuner_is_tuned(const philips_tuner_t *tuner);

/* The card's video input routing: with rf set (the decoder is on the
   tuner's output) the tuner's consumer receives the tuned station, nothing
   when it is not tuned; otherwise the VM's video input. Returns whether the
   input has a station or the video input (true without a tuner). */
bool philips_tuner_select(const philips_tuner_t *tuner, bool rf);

/* The FM receiver, while the tuner is in FM mode (port P2); NULL otherwise
   and on tuners without FM. */
struct fm_radio_receiver_t *philips_tuner_radio_receiver(const philips_tuner_t *tuner);

/* Monotonically incremented whenever the tuner's divider, band/port, or
   charge-pump control changes. */
uint32_t philips_tuner_tune_generation(const philips_tuner_t *tuner);

#endif /* EMU_VID_PHILIPS_TUNER_H */
