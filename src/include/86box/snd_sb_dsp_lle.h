/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SOUND_SB_DSP_LLE_H
#define SOUND_SB_DSP_LLE_H
#include <stdint.h>
struct _device_;
struct sb_dsp_t;
int  sb_dsp_lle_type(const struct _device_ *device, int selected);
int  sb_dsp_lle_rom_available(int type);
void sb_dsp_lle_sync(struct sb_dsp_t *dsp);
void sb_dsp_lle_dma_refresh(struct sb_dsp_t *dsp);
void sb_dsp_lle_irq_refresh(struct sb_dsp_t *dsp);
void sb_dsp_lle_record_music(struct sb_dsp_t *dsp, int16_t left, int16_t right);
#endif
