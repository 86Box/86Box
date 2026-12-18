/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SOUND_SB_DSP_MCU_H
#define SOUND_SB_DSP_MCU_H
#include <stdint.h>

typedef struct sb_dsp_callbacks_t {
    int (*dma_read)(void *priv, int word);                 /* -1 when DMA cannot transfer */
    int (*dma_write)(void *priv, int word, uint16_t data); /* nonzero on success */
    void (*irq)(void *priv, int irq8, int irq16);
    void (*drq)(void *priv, int drq8, int drq16);
    void (*output)(void *priv, int16_t left, int16_t right);
    void (*input)(void *priv, int16_t *left, int16_t *right);
    void (*speaker)(void *priv, int enabled);
    void (*rate)(void *priv, double hz);
    void (*midi)(void *priv, uint8_t data);
    void (*mpu_irq)(void *priv, int set);
    void *priv;
} sb_dsp_callbacks_t;
#endif
