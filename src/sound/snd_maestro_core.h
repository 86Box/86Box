/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          ESS Maestro-2E (ES1978) chip model, also sold as the Canyon3D
 *          (ES1970) on the Diamond Monster Sound MX400. Independent of
 *          86Box: the device file (snd_maestro.c) supplies guest memory,
 *          the interrupt line, the timer and the AC'97 codecs through
 *          mst_host_t.
 *
 * Authors: Z2k Retro and contributors.
 *
 *          Copyright 2026 Z2k Retro.
 */
#ifndef SND_MAESTRO_CORE_H
#define SND_MAESTRO_CORE_H

#include <stdint.h>

#define MST_IO_SIZE 0x100 /* I/O BAR: 256 bytes */
#define MST_RATE    48000 /* wave processor output rate (49.152 MHz / 1024) */
#define MST_BLOCK   32    /* frames per processing block */
#define MST_NR_APUS 64

typedef struct mst_host_t {
    void *priv;
    /* Bus-master reads of guest memory (WaveCache fetches). */
    void (*mem_read)(void *priv, uint32_t addr, uint8_t *buf, uint32_t len);
    void (*mem_write)(void *priv, uint32_t addr, const uint8_t *buf, uint32_t len);
    /* PCI interrupt line level. */
    void (*set_irq)(void *priv, int level);
    /* Periodic "Bob" timer: call mst_timer_expired() every period_us
       microseconds; 0 stops it. */
    void (*timer_arm)(void *priv, double period_us);
    /* AC'97 codecs: 0 = primary (local AC-link), 1 = secondary. */
    uint16_t (*codec_read)(void *priv, int codec, uint8_t reg);
    void (*codec_write)(void *priv, int codec, uint8_t reg, uint16_t val);
    /* Optional log sink (may be NULL). */
    void (*log)(void *priv, const char *msg);
    /* The primary codec's ADC (after its record select and gain), n frames
       at 48 kHz, full scale +-1.0. Called once per block while the chip
       routes the ADC to the DSP (ring bus destination 34h bits 14:12 = 5)
       and the DSP runs. May be NULL (silence). */
    void (*adc)(void *priv, float *l, float *r, int n);
    /* frames of the current block already elapsed (0 to MST_BLOCK), so that
       positions and the sample counter read between blocks move on as on the
       chip, not in whole blocks; may be NULL */
    double (*subframes)(void *priv);
} mst_host_t;

typedef struct mst_chip_t mst_chip_t;

extern mst_chip_t *mst_create(const mst_host_t *host);
extern void        mst_destroy(mst_chip_t *c);
/* Power-on / PCI reset. */
extern void mst_reset(mst_chip_t *c);

/* I/O BAR accesses; addr is the offset into the BAR (0x00-0xff), len 1, 2 or 4. */
extern uint32_t mst_io_read(mst_chip_t *c, uint32_t addr, int len);
extern void     mst_io_write(mst_chip_t *c, uint32_t addr, uint32_t val, int len);

/* What stands in for the DSP (ASSP):
   MST_DSP_OFF       nothing runs; DSP-fed channels are silent
   MST_DSP_HLE       ESMGR's "done" flags answered, its rate converter done in C
   MST_DSP_EMULATED  the uploaded DSP programs run in the interpreter */
#define MST_DSP_OFF      0
#define MST_DSP_HLE      1
#define MST_DSP_EMULATED 2
extern void mst_set_dsp_mode(mst_chip_t *c, int mode);

/* Legacy FM port write (port & 3: 0 index, 1 data, 2 index bank 2, 3 data).
   Latched for the DSP (I/O 0000h/0001h) and raised as DSP interrupt 1. */
extern void mst_fm_write(mst_chip_t *c, int port, uint8_t val);
/* on: the host synthesizes legacy FM, so the DSP's own FM output (DSP-fed
   channels while a DOS FM kernel is loaded) is muted */
extern void mst_set_fm_stub(mst_chip_t *c, int on);
extern int  mst_dos_fm_loaded(const mst_chip_t *c);
/* Whether the chip is capturing from the ADC (34h routes it to the DSP and
   the DSP runs): the host's audio input should be open. */
extern int mst_capture_active(const mst_chip_t *c);

/* Called when the timer armed through host->timer_arm runs out. */
extern void mst_timer_expired(mst_chip_t *c);

/* External interrupt sources (the host's SB/MPU-401 emulation), status
   bits of the Host Interrupt Status register (0x1a): 0x01 SB, 0x02 MPU-401. */
extern void mst_ext_irq(mst_chip_t *c, uint8_t bits, int set);

/* Run one block of MST_BLOCK frames at MST_RATE. out receives interleaved
   front L, front R, rear L, rear R as floats (1.0 = full scale), before
   the codec's volume controls. */
extern void mst_run_block(mst_chip_t *c, float *out);

/* Diagnostics. */
extern int      mst_debug_active_apus(const mst_chip_t *c);
extern uint16_t mst_debug_apu_reg(const mst_chip_t *c, int apu, int reg);
extern void    *mst_debug_dsp(mst_chip_t *c); /* the mdsp_t */
extern uint16_t mst_debug_assp_word(const mst_chip_t *c, int space, uint32_t addr);

#endif
