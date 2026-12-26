/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SOUND_CT1351_H
#define SOUND_CT1351_H
#include "sb_dsp_mcu.h"

typedef struct ct1351_t ct1351_t;
/* Original 4 KiB ROM, 8051 at 12 MHz (one million machine cycles/s). */
ct1351_t *ct1351_create(const uint8_t *rom, int sbpro, const sb_dsp_callbacks_t *cb);
void      ct1351_destroy(ct1351_t *dsp);
void      ct1351_reset(ct1351_t *dsp);
int       ct1351_run(ct1351_t *dsp, int cycles);
uint8_t   ct1351_host_read(ct1351_t *dsp, uint8_t port);
void      ct1351_host_write(ct1351_t *dsp, uint8_t port, uint8_t data);
int       ct1351_drq_state(const ct1351_t *dsp);
int       ct1351_midi_receive(ct1351_t *dsp, uint8_t data);
int       ct1351_midi_space(const ct1351_t *dsp);
uint64_t  ct1351_cycles(const ct1351_t *dsp);
#endif
