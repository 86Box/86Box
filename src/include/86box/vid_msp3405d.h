/* SPDX-License-Identifier: GPL-2.0-or-later
 * Micronas MSP 3405D multistandard sound processor (I2C register model).
 */
#ifndef EMU_VID_MSP3405D_H
#define EMU_VID_MSP3405D_H

#include <stdbool.h>
#include <stdint.h>

#include <86box/vid_video_input.h>

/* ADR_SEL low: write 80h / read 81h. */
#define MSP3405D_DEFAULT_ADDRESS 0x40u

/* I2C subaddresses (datasheet table 5-2). */
#define MSP3405D_SUB_CONTROL 0x00u
#define MSP3405D_SUB_TEST    0x01u
#define MSP3405D_SUB_WR_DEM  0x10u
#define MSP3405D_SUB_RD_DEM  0x11u
#define MSP3405D_SUB_WR_DSP  0x12u
#define MSP3405D_SUB_RD_DSP  0x13u

/* Demodulator registers. */
#define MSP3405D_DEM_STANDARD  0x0020u /* short programming */
#define MSP3405D_DEM_AUTO_FM   0x0021u
#define MSP3405D_DEM_C_AD_BITS 0x0023u
#define MSP3405D_DEM_AUTODET   0x007eu /* result of autodetection */
#define MSP3405D_DEM_STATUS    0x0200u /* stereo and bilingual detection */
#define MSP3405D_DEM_AGC_GAIN  0x021eu
#define MSP3405D_DEM_PLL_CAPS  0x021fu

/* DSP registers. */
#define MSP3405D_DSP_VOLUME     0x0000u
#define MSP3405D_DSP_IDENT_MODE 0x0015u
#define MSP3405D_DSP_STEREO_DET 0x0018u
#define MSP3405D_DSP_VERSION    0x001eu /* H: hardware version, L: major revision */
#define MSP3405D_DSP_PRODUCT    0x001fu /* H: product code, L: ROM version */

/* MSP 3405D-B3: hardware 02h, family revision 04h (D), product 05h, ROM 23h. */
#define MSP3405D_VERSION_CODE 0x0204u
#define MSP3405D_PRODUCT_CODE 0x0523u

/* Short programming code of FM radio (10.7 MHz IF, 50 us deemphasis). */
#define MSP3405D_STD_FM_RADIO 0x0040u

#define MSP3405D_DEM_REGS 0x100u
#define MSP3405D_DSP_REGS 0x40u

#ifdef __cplusplus
extern "C" {
#endif

struct fm_radio_receiver_t;

typedef struct msp3405d_t {
    uint16_t dem[MSP3405D_DEM_REGS]; /* demodulator write registers */
    uint16_t dsp[MSP3405D_DSP_REGS]; /* DSP write registers (readable) */
    uint16_t control;
    uint16_t autodetect;             /* demodulator 007Eh */

    /* I2C transfer state. */
    uint8_t  subaddress;
    uint8_t  byte_index;
    uint8_t  data[4];
    uint16_t read_addr;
    uint16_t read_word;
    bool     reading;

    /* Input carrier state: a present video signal stands in for a
     * detected sound carrier, at the frequency of its TV system. */
    bool     carrier;
    uint8_t  sound_if;
    bool   (*input_enabled)(void *priv); /* Board input routing. */
    void    *input_priv;

    /* FM radio: the 10.7 MHz IF of the board's tuner, while it is in FM mode
     * (NULL when the board has no FM tuner). */
    struct fm_radio_receiver_t *(*radio)(void *priv);
    bool     radio_carrier; /* a station strong enough to unmute */
    bool     radio_stereo;  /* and its 19 kHz pilot */

    /* Audio out to the sound cards' line in (vid_msp3405d_i2c.c). */
    bool     audio_attached;
    uint32_t audio_pos;     /* 16.16 position between audio_prev and the next frame */
    int16_t  audio_prev[2]; /* last source frame used */

    /* The board's video input consumer, when the card routes its tuner's
     * stations to it (NULL: the VM-wide video input). */
    struct video_input_consumer_t *source;
    video_input_audio_reader_t     source_reader;
} msp3405d_t;

/* The sound carrier of the input's TV system (table 3-1). */
typedef enum msp3405d_sound_if_t {
    MSP3405D_SIF_4_5, /* M/N */
    MSP3405D_SIF_5_5, /* B/G/H */
    MSP3405D_SIF_6_0, /* I */
    MSP3405D_SIF_6_5  /* D/K, L (6.5 MHz is taken as L's AM carrier) */
} msp3405d_sound_if_t;

/* Power-on reset or CONTROL bit 15. */
void     msp3405d_reset(msp3405d_t *msp);
void     msp3405d_set_input(msp3405d_t *msp, bool carrier, msp3405d_sound_if_t sound_if);
void     msp3405d_set_radio(msp3405d_t *msp, bool carrier, bool stereo);

/* Bus protocol: start (with direction), byte writes (return ACK), byte reads, stop. */
void     msp3405d_start(msp3405d_t *msp, bool read);
bool     msp3405d_write(msp3405d_t *msp, uint8_t byte);
uint8_t  msp3405d_read(msp3405d_t *msp);
void     msp3405d_stop(msp3405d_t *msp);

/* Register access without the bus, for card code and tests. */
void     msp3405d_write_dem(msp3405d_t *msp, uint16_t addr, uint16_t val);
void     msp3405d_write_dsp(msp3405d_t *msp, uint16_t addr, uint16_t val);
uint16_t msp3405d_read_dem(const msp3405d_t *msp, uint16_t addr);
uint16_t msp3405d_read_dsp(const msp3405d_t *msp, uint16_t addr);
bool     msp3405d_in_reset(const msp3405d_t *msp);

/* Runs stereo frames of source audio through the SCART1 output path in place. */
void     msp3405d_render(const msp3405d_t *msp, int16_t *samples, unsigned frames);

/* 86Box I2C adapter (vid_msp3405d_i2c.c). The adapter refreshes the input
 * carrier from the VM-wide video input before each transfer. */
void     msp3405d_i2c_attach(void *i2c_bus, uint8_t addr7, msp3405d_t *msp,
                            bool (*input_enabled)(void *priv), void *input_priv);
/* Connects the FM IF of the board's tuner (call after msp3405d_i2c_attach);
 * radio() returns the tuner's receiver while it is in FM mode. */
void     msp3405d_set_radio_source(msp3405d_t *msp,
                                   struct fm_radio_receiver_t *(*radio)(void *priv));
void     msp3405d_i2c_detach(void *i2c_bus, uint8_t addr7, msp3405d_t *msp);
/* Takes the input carrier and audio from what the consumer receives (the
 * tuned TV station) after input_enabled has routed it. */
void     msp3405d_set_video_source(msp3405d_t *msp, struct video_input_consumer_t *source);

/* Cables the SCART1 output to the sound cards' line in, fed from the
 * VM-wide video input's audio. */
void     msp3405d_audio_attach(msp3405d_t *msp);
void     msp3405d_audio_set_id(msp3405d_t *msp, const char *id);
void     msp3405d_audio_detach(msp3405d_t *msp);

#ifdef __cplusplus
}
#endif

#endif /* EMU_VID_MSP3405D_H */
