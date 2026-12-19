/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_CHEETAH_H
#define PS_CHEETAH_H

#include "physical_storage.h"
typedef struct ps_cheetah ps_cheetah;
enum {
    PS_CHEETAH_HZ=25000000,
    PS_CHEETAH_MOTOR=1,
    PS_CHEETAH_POSITION=2,
    PS_CHEETAH_READY=4
};
typedef struct ps_cheetah_output {
    uint64_t cycles;
    uint32_t pc,fault,flags;
    double rpm,position;
} ps_cheetah_output;

const uint8_t *ps_cheetah_flash(const ps_cheetah *b);
uint32_t ps_cheetah_crc32(const uint8_t *p,uint32_t size);
ps_cheetah *ps_cheetah_create(const uint8_t *main_rom, uint32_t main_size,
                              const uint8_t *aux, uint32_t aux_size);
ps_cheetah *ps_cheetah_clone(const ps_cheetah *b);
void ps_cheetah_free(ps_cheetah *b);
void ps_cheetah_reset(ps_cheetah *b);
void ps_cheetah_tick(ps_cheetah *b,const ps_state *state,const ps_config *config,
                     ps_cheetah_output *out);
unsigned ps_cheetah_seek(const ps_cheetah *board,unsigned cylinder,unsigned gate,
                         unsigned *target,unsigned *command);
#endif
