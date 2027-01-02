/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for AD1848 / CS4248 / CS4231 (Windows Sound System) codec emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          TheCollector1995, <mariogplayer@gmail.com>
 *          RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2018-2020 TheCollector1995.
 *          Copyright 2021-2025 RichardG.
 */
#include <86box/fifo8.h>
#include <86box/fifo.h>
#ifndef SOUND_AD1848_H
#define SOUND_AD1848_H

enum {
    AD1848_TYPE_DEFAULT   = 0,
    AD1848_TYPE_CS4248    = 1,
    AD1848_TYPE_OPTI930   = 2,
    AD1848_TYPE_CS4231    = 3,
    AD1848_TYPE_INTERWAVE = 4,
    AD1848_TYPE_CS4232    = 5,
    AD1848_TYPE_CS4236    = 6,
    AD1848_TYPE_CS4236B   = 7,
    AD1848_TYPE_CS4235    = 8
};

enum {
    AD1848_AUX1    = 2,
    AD1848_AUX2    = 4,
    AD1848_OUT     = 6,
    AD1848_LINE_IN = 18,
    AD1848_MONO    = 26
};

typedef struct ad1848_t {
    /* Optional board-level IRQ routing, for codecs sharing a line with
       another sound engine. NULL retains the direct PIC connection. */
    void (*irq_update)(void *priv, int level);
    void *irq_priv;
    uint8_t type;
    uint8_t index;
    uint8_t xindex;
    uint8_t regs[32];
    uint8_t xregs[32];
    uint8_t status; /* 16 original registers + 16 CS4231A extensions + 32 CS4236 extensions */
    uint8_t opti930_mode2;
    uint8_t iw_mode3;

    int     count;
    int     rec_count;
    uint8_t trd;
    uint8_t mce;
    uint8_t wten : 1;

    int16_t out_l;
    int16_t out_r;
    int8_t  cd_vol_reg;
    double  cd_vol_l;
    double  cd_vol_r;
    int     fm_vol_l;
    int     fm_vol_r;
    uint8_t fmt_mask;
    uint8_t wave_vol_mask;

    uint8_t enable : 1;
    uint8_t fifo_enable : 1;
    uint8_t rec_enable : 1;
    uint8_t irq    : 4;
    uint8_t dma    : 3;
    uint8_t dma2   : 3;
    int     adpcm_predictor[2];
    int16_t adpcm_step_index[2];
    int     freq;
    int     rec_freq;
    uint8_t adpcm_data;
    int     adpcm_pos;

    uint8_t  dma_ff;
    uint8_t  rec_dma_ff;
    uint32_t dma_data;
    uint16_t rec_dma_data;

    pc_timer_t timer_count;
    pc_timer_t rec_timer_count;
    uint64_t   timer_latch;
    uint64_t   rec_timer_latch;

    pc_timer_t cs4231a_irq_timer;
    int        irq_timer_count;

    /* Playback FIFO */
    void      *play_fifo;
    pc_timer_t fifo_play_timer;


    int     record_pos_read;
    int     record_pos_write_mic;
    int     record_phase_mic;
    int     record_denom_mic;
    int     record_rate_mic;
    int32_t record_prev_l_mic;
    int32_t record_prev_r_mic;
    int     record_prev_valid_mic;
    int     record_aa_active_mic;
    double  record_aa_b0_mic;
    double  record_aa_b1_mic;
    double  record_aa_b2_mic;
    double  record_aa_a1_mic;
    double  record_aa_a2_mic;
    double  record_aa_z1_mic[2];
    double  record_aa_z2_mic[2];
    int16_t record_buffer[0x10000];
    int16_t buffer[SOUNDBUFLEN * 2];
    int     pos;

    const int *clock; /* NULL: the shared stream clock */

    /* The sound source only this codec plays into (NULL: none, or one shared
       with other parts of the board). Its rate follows the codec's playback
       rate. Set with ad1848_set_source; not touched by ad1848_init. */
    void *src;

    /* The mixer input the board wires its Line In jack to (AD1848_AUX1,
       AD1848_AUX2 or AD1848_LINE_IN; 0: none), for ad1848_line_gain. Not
       touched by ad1848_init. */
    uint8_t line_reg;

    /* What the board has on the codec's AUX1 input, for the ADC: the sample
       of each side now, at the DAC's scale (NULL: the ADC records the
       host's inputs only). Not touched by ad1848_init. */
    void (*aux1_in)(void *priv, double *l, double *r);
    void *aux1_priv;

    void   *cram_priv;
    void   (*cram_write)(uint16_t addr, uint8_t val, void *priv);
    uint8_t (*cram_read)(uint16_t addr, void *priv);
} ad1848_t;

extern void ad1848_setirq(ad1848_t *ad1848, int irq);
extern void ad1848_setdma(ad1848_t *ad1848, int dma);
extern void ad1848_setdma2(ad1848_t *ad1848, int dma);
extern void ad1848_updatevolmask(ad1848_t *ad1848);

extern uint8_t ad1848_read(uint16_t addr, void *priv);
extern void    ad1848_write(uint16_t addr, uint8_t val, void *priv);

extern void ad1848_update(ad1848_t *ad1848);
/* Feed interleaved host microphone and cabled Line In to the ADC ring. */
extern void ad1848_capture_split(ad1848_t *ad1848, const int16_t *host,
                                 const int16_t *line, int frames, int input_rate);
/* Microphone gain ahead of the ADC input selector: 10 with LMGE/RMGE set, else 1. */
extern int  ad1848_mic_boost(const ad1848_t *ad1848, int channel);
extern void ad1848_speed_changed(ad1848_t *ad1848);
extern void ad1848_set_cd_audio_channel(void *priv, int channel);
extern void ad1848_filter_cd_audio(int channel, double *buffer, void *priv);
extern void ad1848_filter_channel(void* priv, int channel, double* out_l, double* out_r);
extern void ad1848_update_cd_vol(ad1848_t *ad1848);
extern void ad1848_get_input_gain(const ad1848_t *ad1848, int channel, double *l, double *r);
extern void ad1848_set_fm_volume(ad1848_t *ad1848, int channel, uint8_t val, int internal);
extern void ad1848_line_gain(void *priv, double *l, double *r);
extern void ad1848_set_source(ad1848_t *ad1848, void *src);

extern void ad1848_init(ad1848_t *ad1848, uint8_t type);

#endif /*SOUND_AD1848_H*/
