/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Philips TDA9850 BTSC stereo/SAP decoder (I2C register model).
 *
 * Authors: skiretic.
 *
 *          Copyright 2026 skiretic.
 */
#ifndef EMU_VID_TDA9850_H
#define EMU_VID_TDA9850_H

#include <stdbool.h>
#include <stdint.h>

#include <86box/vid_video_input.h>

/* Slave address: 1011010 with pin MAD grounded (write B4h), 1011011 with it
   open (write B6h). TDA9850 datasheet, Table 1, p. 15. */
#define TDA9850_ADDR_MAD_GND  0x5au
#define TDA9850_ADDR_MAD_OPEN 0x5bu

/* Subaddresses, in auto-increment order (Table 5, p. 16). */
#define TDA9850_CON1 0x04u /* ST3-ST0: stereo noise threshold */
#define TDA9850_CON2 0x05u /* SP3-SP0: SAP noise threshold */
#define TDA9850_CON3 0x06u /* SAP, STEREO, SMU, LMU */
#define TDA9850_CON4 0x07u /* L3-L0: input level adjustment */
#define TDA9850_ALI1 0x08u /* A14-A10: wideband expander alignment */
#define TDA9850_ALI2 0x09u /* STS, A24-A20: spectral expander alignment */
#define TDA9850_ALI3 0x0au /* ADJ, TC2-TC0 */
#define TDA9850_REGS 7

/* CON3 bits (Table 6, p. 16). */
#define TDA9850_CON3_SAP    0x80u
#define TDA9850_CON3_STEREO 0x40u
#define TDA9850_CON3_SMU    0x10u
#define TDA9850_CON3_LMU    0x08u

/* ALR1/ALR2 bits (Table 2, p. 15). */
#define TDA9850_ALR_SAPP 0x40u
#define TDA9850_ALR_STP  0x20u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tda9850_t {
    void   *bus;
    uint8_t addr;
    uint8_t regs[TDA9850_REGS]; /* CON1-CON4, ALI1-ALI3 */
    int32_t level_q12;          /* CON4 gain, 4096 = 0 dB */

    /* I2C transfer state. */
    uint8_t subaddress;
    bool    have_subaddress;
    bool    read_alr2;

    /* Audio in: the board's video input consumer (NULL: the VM-wide video
       input), while input_enabled says the board routes it here. */
    bool (*input_enabled)(void *priv);
    void                          *input_priv;
    struct video_input_consumer_t *source;
    video_input_audio_reader_t     reader;
    bool                           source_audio; /* the last read had audio */
} tda9850_t;

/* Attaches at addr7 and cables OUTL/OUTR to the sound cards' line in. */
tda9850_t *tda9850_init(void *bus, uint8_t addr7, bool (*input_enabled)(void *priv), void *input_priv);
void       tda9850_close(tda9850_t *dev);
/* Power-on reset. */
void       tda9850_reset(tda9850_t *dev);
/* Takes the audio from what the consumer receives (the tuned TV station). */
void       tda9850_set_video_source(tda9850_t *dev, struct video_input_consumer_t *source);
/* Tags OUTL/OUTR's line-in source with its card's internal_name. */
void       tda9850_set_audio_id(tda9850_t *dev, const char *id);

/* Register value by subaddress (CON1-ALI3), for card code and tests. */
uint8_t    tda9850_reg(const tda9850_t *dev, uint8_t subaddress);
/* The STP bit: modeled as set while the video input audio is routed to the
   decoder and present (see vid_tda9850.c). */
bool       tda9850_stereo_pilot(tda9850_t *dev);
/* Runs stereo frames of composite audio through the level stage and the
   mode and mute switch to OUTL/OUTR, in place. */
void       tda9850_render(const tda9850_t *dev, int16_t *samples, unsigned frames, bool stereo);

#ifdef __cplusplus
}
#endif

#endif /* EMU_VID_TDA9850_H */
