/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound part of the MELCO WSN-A2F/A4F window accelerator.
 */
#ifndef SOUND_PC98_WSN_H
#define SOUND_PC98_WSN_H

#include <stdint.h>

extern const device_t pc98_wsn_sound_device;
extern const device_t pc98_wsn_pcm_sound_device;

/* The board's control registers that reach the sound part: 51E0h (FM
   interrupt mask), 57E1h (sound ID) and 5BE1h (PCM enable). */
extern void pc98_wsn_snd_set_ctrl(void *priv, uint8_t fm_ctrl, uint8_t sys_ctrl, uint8_t pcm_ctrl);

#endif
