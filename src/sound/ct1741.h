/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SOUND_CT1741_H
#define SOUND_CT1741_H

#include <stdint.h>

typedef struct ct1741_t ct1741_t;
#include "sb_dsp_mcu.h"

/* Decrypted, unmodified 8 KiB MCU ROM. One machine cycle is 12/24 MHz. */
ct1741_t *ct1741_create(const uint8_t *rom, const sb_dsp_callbacks_t *cb);
void      ct1741_destroy(ct1741_t *dsp);
void      ct1741_reset(ct1741_t *dsp);
void      ct1741_set_csp_enabled(ct1741_t *dsp, int enabled);
int       ct1741_run(ct1741_t *dsp, int cycles);
uint8_t   ct1741_host_read(ct1741_t *dsp, uint8_t port);
void      ct1741_host_write(ct1741_t *dsp, uint8_t port, uint8_t data);
int       ct1741_drq_state(const ct1741_t *dsp);
int       ct1741_midi_receive(ct1741_t *dsp, uint8_t data);
int       ct1741_midi_space(const ct1741_t *dsp);
uint64_t  ct1741_cycles(const ct1741_t *dsp);
uint8_t   ct1741_mpu_read(ct1741_t *dsp, uint8_t port);
void      ct1741_mpu_write(ct1741_t *dsp, uint8_t port, uint8_t data);
void      ct1741_mpu_reset(ct1741_t *dsp);

#endif
