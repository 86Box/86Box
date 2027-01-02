#ifndef SOUND_SND_SB_DSP_H
#define SOUND_SND_SB_DSP_H

#include <86box/midi.h>

#include <86box/fifo.h>
#include <86box/snd_sb_asp.h>

/*Sound Blaster Clones, for quirks*/
#define SB_SUBTYPE_DEFAULT             0  /* Handle as a Creative card */
#define SB_SUBTYPE_CLONE_AZT2316A_0X11 1  /* Aztech Sound Galaxy Pro 16 AB, DSP 3.1 - SBPRO2 clone */
#define SB_SUBTYPE_CLONE_AZT1605_0X0C  2  /* Aztech Sound Galaxy Nova 16 Extra /
                                             Packard Bell Forte 16, DSP 2.1 - SBPRO2 clone */
#define SB_SUBTYPE_CLONE_AZTPR16_0X09  3  /* Aztech Sound Galaxy Pro 16 Extra */
#define SB_SUBTYPE_CLONE_AZT2316R_0X12 4  /* Aztech Sound Galaxy Pro 16 II */
#define SB_SUBTYPE_CLONE_AZT2320_0X13  5  /* Aztech AZT2320 */
#define SB_SUBTYPE_MVD201              6  /* Media Vision MVD201A Thunder, found on the Thunder Board and PAS16 */
#define SB_SUBTYPE_MVD1216             7  /* Media Vision MVD1216B Jazz16, found on the Pro Sonic 16 */
#define SB_SUBTYPE_YMF7XX              8  /* Yamaha YMF-701/71x */
#define SB_SUBTYPE_ESS_ES488           9  /* ESS Technology ES488 */
#define SB_SUBTYPE_ESS_ES1488        0xa  /* ESS Technology ES1488 */
#define SB_SUBTYPE_ESS_ES688         0xb  /* ESS Technology ES688 */
#define SB_SUBTYPE_ESS_ES1688        0xc  /* ESS Technology ES1688 */
#define SB_SUBTYPE_ESS_ES1788        0xd  /* ESS Technology ES1788 */
#define SB_SUBTYPE_ESS_ES1888        0xe  /* ESS Technology ES1888 */
#define SB_SUBTYPE_ESS_ES1887        0xf  /* ESS Technology ES1887 */
#define SB_SUBTYPE_ESS_ES1868        0x10 /* ESS Technology ES1868 */
#define SB_SUBTYPE_ESS_ES1869        0x11 /* ESS Technology ES1869 */

/* ESS-related */
#define IS_ESS(dsp) ((dsp)->sb_subtype >= SB_SUBTYPE_ESS_ES488)    /* Check for future ESS cards here */
#define IS_NOT_ESS(dsp) ((dsp)->sb_subtype < SB_SUBTYPE_ESS_ES488) /* Check for future ESS cards here */

/* aztech-related */
#define IS_AZTECH(dsp)     ((dsp)->sb_subtype == SB_SUBTYPE_CLONE_AZT2320_0X13 || (dsp)->sb_subtype == SB_SUBTYPE_CLONE_AZT2316R_0X12 || (dsp)->sb_subtype == SB_SUBTYPE_CLONE_AZT2316A_0X11 || (dsp)->sb_subtype == SB_SUBTYPE_CLONE_AZT1605_0X0C || (dsp)->sb_subtype == SB_SUBTYPE_CLONE_AZTPR16_0X09) /* check for future AZT cards here */
#define AZTECH_EEPROM_SIZE 36

typedef struct sb_dsp_t {
    int   sb_type;
    int   sb_subtype; /* which clone */
    void *parent;     /* "sb_t *" if default subtype, "azt2316a_t *" if aztech. */

    int sb_8_length;
    int sb_8_origlength;
    int sb_8_format;
    int sb_8_autoinit;
    int sb_8_pause;
    int sb_8_enable;
    int sb_8_autolen;
    int sb_8_output;
    int sb_8_dmanum;
    int sb_16_length;
    int sb_16_origlength;
    int sb_16_format;
    int sb_16_autoinit;
    int sb_16_pause;
    int sb_16_enable;
    int sb_16_autolen;
    int sb_16_output;
    int sb_16_dmanum;
    int sb_16_8_dmanum;
    int sb_16_dma_enabled;
    int sb_16_dma_supported;
    int sb_16_dma_translate;
    int jazz16_16bit;
    uint8_t jazz16_dma_cfg;
    uint8_t jazz16_irq_cfg;
    int sb_pausetime;
    int (*dma_readb)(void *priv);
    int (*dma_readw)(void *priv);
    int (*dma_writeb)(void *priv, uint8_t val);
    int (*dma_writew)(void *priv, uint16_t val);
    void *dma_priv;

    uint8_t sb_read_data[256];

    uint8_t dma_ff;
    int     dma_data;

    int     sb_read_wp;
    int     sb_read_rp;
    int     sb_read_used;
    int     sb_speaker;
    int     muted;

    int sb_data_stat;

    int midi_in_sysex;
    int midi_in_poll;
    int uart_midi;
    int uart_irq;
    int onebyte_midi;
    int midi_in_timestamp;

    int sb_irqnum;
    void (*irq_update)(void *priv, int set);
    void  *irq_priv;

    uint8_t sbe2;
    int     sbe2count;

    uint8_t sb_data[8];

    int sb_freq;

    int16_t sbdat;
    int     sbdat2;
    int16_t sbdatl;
    int16_t sbdatr;

    uint8_t sbref;
    int8_t  sbstep;

    uint8_t activity;

    int sbdacpos;

    int sbleftright;
    int sbleftright_default;
    int sbleftrighti;

    int     sbreset;
    uint8_t sbreaddat;
    uint8_t sb_command;
    uint8_t sb_last_command;
    uint8_t sb_test;
    int     sb_timei;
    int     sb_timeo;

    int sb_irq8;
    int sb_irq16;
    int sb_irq401;
    int sb_irqm8;
    int sb_irqm16;
    int sb_irqm401;

    uint8_t sb_has_real_opl;

    uint8_t asp_disabled; /* Optional socket unpopulated; old devices default to present. */
    uint8_t sb_asp_regs[256];
    uint8_t sb_asp_mode;

    int     sb_asp_ram_index;

    asp_t      asp;
    pc_timer_t asp_timer;
    uint8_t    asp_running;
    uint8_t    asp_lock;       /* Uploads are refused while nonzero. */
    uint8_t    asp_program_id[2];
    uint16_t   asp_checksum;   /* Of the program being uploaded. */
    uint8_t    asp_request;    /* The program wants playback data. */
    uint8_t    asp_due;        /* The next sample brings playback data. */
    uint8_t    asp_rec_ready;
    uint16_t   asp_play[2];    /* Playback data from the PC. */
    uint16_t   asp_rec[2];     /* Recorded data to the PC. */
    uint16_t   asp_adc[2];     /* Input sample. */
    uint16_t   asp_host;       /* Parameter from the PC. */
    uint16_t   asp_reply;      /* Reply to the PC. */
    double     asp_adc_phase;

    uint8_t sb_8051_ram[256];

    int sbenable;
    int sb_enable_i;

    int state;

    pc_timer_t output_timer;
    pc_timer_t input_timer;

    /* Output before the current output transfer, and its samples so far. */
    int16_t out_prev;
    int16_t out_prev_l;
    int16_t out_prev_r;
    int     out_count;

    double sblatcho;
    double sblatchi;

    uint16_t sb_addr;

    int stereo;
    int stereoi;

    int asp_data_len;

    midi_tx_t  midi_tx;
    pc_timer_t wb_timer;
    int        wb_full;

    pc_timer_t irq_timer;
    pc_timer_t irq16_timer;

    /* SB16 DSP timer, commands 4Eh (one-shot) and 4Fh (repeating). */
    pc_timer_t tmr_timer;
    uint16_t   tmr_count;
    int        tmr_repeat;
    int        sb_irqtmr;

    int busy_count;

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
    double     rate_latch; /* Output period last passed on to the host source */

    uint8_t azt_eeprom[AZTECH_EEPROM_SIZE]; /* the eeprom in the Aztech cards is attached to the DSP */

    uint8_t  ess_regs[256]; /* ESS registers. */
    uint8_t  ess_playback_mode;
    uint8_t  ess_extended_mode;
    uint8_t  ess_reload_len;
    uint32_t ess_dma_counter;
    uint8_t  ess_input_gain;
    uint8_t  ess_input_gain_l;
    uint8_t  ess_input_gain_r;

    /* IRQ status flags (0x22C) */
    uint8_t  ess_irq_generic;
    uint8_t  ess_irq_dmactr;
    uint8_t  ess_irq_fifohe;

    /* the Audio 1 FIFO as seen by Extended mode programmed I/O (Audio_Base+Fh). While
       it is in use the DMA hooks point at it, the card's own ones saved here. */
    uint8_t  ess_fifo[256];
    uint8_t  ess_fifo_rp;
    uint8_t  ess_fifo_wp;
    uint16_t ess_fifo_count;
    uint8_t  ess_fifo_he;
    uint8_t  ess_pio;
    int    (*ess_pio_saved_readb)(void *priv);
    int    (*ess_pio_saved_readw)(void *priv);
    int    (*ess_pio_saved_writeb)(void *priv, uint8_t val);
    int    (*ess_pio_saved_writew)(void *priv, uint16_t val);
    void    *ess_pio_saved_priv;

    /* ESPCM */
    fifo64_t *espcm_fifo;
    uint8_t   espcm_fifo_reset;
    uint8_t   espcm_mode;              /* see ESPCM in "NON-PCM SAMPLE FORMATS" deflist in snd_sb_dsp.c */
    uint8_t   espcm_sample_idx;
    uint8_t   espcm_range;
    uint8_t   espcm_byte_buffer[4];
    uint8_t   espcm_code_buffer[19];   /* used for ESPCM_3 and for ESPCM_4 recording */
    int8_t    espcm_sample_buffer[19]; /* used for ESPCM_4 recording */
    uint8_t   espcm_table_index;       /* used for ESPCM_3 */
    uint8_t   espcm_last_value;        /* used for ESPCM_3 */

    /* ESS ES1688 switchable DSP version */
    uint8_t   ess_dsp_v2_mode;

    /* OPL3-SA switchable DSP version */
    uint8_t   opl3sa_dsp_ver;

    /* ESS ES188x IRQ mode */
    uint8_t  es188x_irq_mode;

    /* ChipChat */
    uint8_t  is_chipchat;

    /* ESS ES1869 DAC1 divider mode */
    uint8_t  es1869_divider_mode;

    /* ESS ES488 mixer */
    double  es488_voice;
    uint8_t es488_voice_reg;
    uint8_t es488_source;

    mpu_t *mpu;
} sb_dsp_t;

static inline int
IS_MV201(const sb_dsp_t *dsp)
{
    return dsp->sb_subtype == SB_SUBTYPE_MVD201;
}

static inline int
IS_MV1216(const sb_dsp_t *dsp)
{
    return dsp->sb_subtype == SB_SUBTYPE_MVD1216;
}

extern void sb_dsp_input_msg(void *priv, uint8_t *msg, uint32_t len);

extern int  sb_dsp_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int abort);

extern int  sb_dsp_input_remain(void *priv);

extern void sb_dsp_set_mpu(sb_dsp_t *dsp, mpu_t *src_mpu);

extern void sb_dsp_init(sb_dsp_t *dsp, int type, int subtype, void *parent);
extern void sb_dsp_close(sb_dsp_t *dsp);
extern void sb_doreset(sb_dsp_t *dsp);

extern void sb_dsp_setirq(sb_dsp_t *dsp, int irq);
extern void sb_dsp_setdma8(sb_dsp_t *dsp, int dma);
extern void sb_dsp_setdma16(sb_dsp_t *dsp, int dma);
extern void sb_dsp_setdma16_8(sb_dsp_t *dsp, int dma);
extern void sb_dsp_setdma16_enabled(sb_dsp_t *dsp, int enabled);
extern void sb_dsp_setdma16_supported(sb_dsp_t *dsp, int supported);
extern void sb_dsp_setdma16_translate(sb_dsp_t *dsp, int translate);
extern void sb_dsp_setaddr(sb_dsp_t *dsp, uint16_t addr);
extern uint8_t sb_read(uint16_t addr, void *priv);
extern void    sb_write(uint16_t addr, uint8_t val, void *priv);

extern void sb_dsp_speed_changed(sb_dsp_t *dsp);

extern void sb_dsp_poll(sb_dsp_t *dsp, int16_t *l, int16_t *r);

extern void sb_dsp_set_real_opl(sb_dsp_t *dsp, uint8_t has_real_opl);

extern void sb_dsp_set_stereo(sb_dsp_t *dsp, int stereo);

extern void sb_dsp_update(sb_dsp_t *dsp);
extern void sb_update_mask(sb_dsp_t *dsp, int irqm8, int irqm16, int irqm401);

extern void sb_dsp_irq_attach(sb_dsp_t *dsp, void (*irq_update)(void *priv, int set), void *priv);
extern void sb_dsp_dma_attach(sb_dsp_t *dsp,
                              int (*dma_readb)(void *priv),
                              int (*dma_readw)(void *priv),
                              int (*dma_writeb)(void *priv, uint8_t val),
                              int (*dma_writew)(void *priv, uint16_t val),
                              void *priv);

#endif /* SOUND_SND_SB_DSP_H */
