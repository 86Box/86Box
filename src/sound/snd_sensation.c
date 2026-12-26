/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Tandy Sensation 1 (25-1650)/VIS custom audio emulation.
 *
 *          Combination of a Yamaha OPL3, MMA (YMZ263B) and the undocumented
 *          VIS 16-bit DAC/mixer hardware. The mixer is based around a pair of
 *          Fujitsu MB87077s accessed through two sets of indexed registers on
 *          the DAC.
 *
 *          Despite the presence of both an OPL3 and an MMA the hardware is
 *          not Adlib Gold-compatible (it lacks the EEPROM, Philips TDA8425
 *          volume/tone control and the Adlib Gold control regsisters.)
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          TheCollector1995, <mariogplayer@gmail.com>
 *          win2kgamer
 *
 *          Copyright 2013-2020 Sarah Walker.
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2018-2025 TheCollector1995.
 *          Copyright 2026 win2kgamer
 *          Copyright 2026 Xeon3D.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/filters.h>
#include <86box/io.h>
#include <86box/midi.h>
#include <86box/timer.h>
#include <86box/pic.h>
#include <86box/sound.h>
#include <86box/snd_opl.h>
#include <86box/snd_ymz263b.h>
#include <86box/plat_unused.h>
#include "cpu.h"
#include <86box/log.h>

#ifdef ENABLE_SENSATION_LOG
int sensation_do_log = ENABLE_SENSATION_LOG;

static void
sensation_log(void *priv, const char *fmt, ...)
{
    if (sensation_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define sensation_log(fmt, ...)
#endif

static int visdac_vols_6bits[64];

typedef struct sensation_t {
    int mma_irq;
    int mma_dma;
    int visdac_irq;
    int visdac_dma;

    int     sensation_mma_addr;
    uint8_t sensation_mma_regs[2][0xe];

    int     sensation_mma_enable[2];
    uint8_t sensation_mma_fifo[2][256];
    int     sensation_mma_fifo_start[2];
    int     sensation_mma_fifo_end[2];
    uint8_t sensation_mma_status;

    int16_t sensation_mma_out[2];
    int     sensation_mma_intpos[2];

    pc_timer_t sensation_mma_timer_count;

    uint8_t sensation_midi_ctrl;
    uint8_t midi_queue[16];
    int     midi_r;
    int     midi_w;
    int     midi_used;
    int     uart_in;
    midi_tx_t midi_tx;
    int     uart_out;
    int     sysex;

    struct {
        int timer0_latch;
        int timer0_count;
        int timerbase_latch;
        int timerbase_count;
        int timer1_latch;
        int timer1_count;
        int timer2_latch;
        int timer2_count;
        int timer2_read;

        int voice_count[2];
        int voice_latch[2];
    } sensation_mma;

    fm_drv_t opl;

    int16_t mma_buffer[2][SOUNDBUFLEN];

    int pos;

    int finish_dma;
    int mma_irq_status;

    uint8_t visdac_regs[16];
    uint8_t visdac_iregs0[16];
    uint8_t visdac_iregs1[16];
    uint8_t visdac_imute[2];
    uint8_t visdac_mode;
    uint8_t visdac_ctrl;
    uint8_t visdac_dma_ff;
    uint32_t visdac_dma_data;
    uint16_t visdac_freq;

    pc_timer_t visdac_timer_count;
    uint64_t visdac_timer_latch;
    uint64_t visdac_timer_latch_cur; /* period the timer runs at, 0 to re-phase */
    int visdac_enable;

    int16_t visdac_buffer[SOUNDBUFLEN * 2];
    int visdac_pos;
    void       *src_snd;
    const int  *clock;
    void       *src_mma;
    const int  *clock_mma;
    void       *src_visdac;
    void       *line_mon; /* the mixer playing the line in */
    const int  *clock_visdac;
    int visdac_irq_status;
    uint8_t visdac_dma_nodata;

    int16_t visdac_out_l;
    int16_t visdac_out_r;

    int visdac_count;

    double cd_vol_l;
    double cd_vol_r;
    int    fm_vol_l;
    int    fm_vol_r;
    int    wave_vol_l;
    int    wave_vol_r;

    void * log; /* New logging system */

    mma_play_adpcm_t play_adpcm[2];
    int              play_dma_channel;

    /* the MMA's recording side. */
    mma_rec_t rec;
    int       rec_on[2];
    int       rec_count[2];
    int       rec_dma_ch;   /* interleaved DMA: the channel whose unit goes next */
    int       rec_dma_byte; /* bytes of that unit already gone */
    int       rec_above[2];  /* the FIFO was above its level at the last check */
} sensation_t;

static void sensation_mma_follow_rate(sensation_t *dev);

void sensation_mma_timer_poll(void *priv);
void sensation_mma_update(sensation_t *dev);

void
sensation_filter_cd_audio(int channel, double *buffer, void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    const double cd_vol = channel ? dev->cd_vol_r : dev->cd_vol_l;
    double       c      = ((*buffer  * cd_vol / 4.0)) / 65536.0;

    *buffer = c;
}

/* Line In into the output mix: the VIS mixer's mic/line/phone pair (set 1,
   channels 2 and 3) at CD audio's scale, silent while muted. */
static void
sensation_line_gain(void *priv, double *l, double *r)
{
    const sensation_t *dev = (const sensation_t *) priv;
    const uint8_t      m1  = dev->visdac_imute[1];

    *l = (m1 & 0x04) ? 0.0 : (visdac_vols_6bits[dev->visdac_iregs1[6] & 0x3f] / 4.0) / 65536.0;
    *r = (m1 & 0x08) ? 0.0 : (visdac_vols_6bits[dev->visdac_iregs1[7] & 0x3f] / 4.0) / 65536.0;
}

void
sensation_visdac_update(sensation_t *dev)
{
    for (; dev->visdac_pos < SOUND_CLOCK(dev->clock_visdac, sound_pos_global); dev->visdac_pos++) {
        dev->visdac_buffer[dev->visdac_pos * 2]     = dev->visdac_out_l;
        dev->visdac_buffer[dev->visdac_pos * 2 + 1] = dev->visdac_out_r;
    }
}

/* The sample counter counts 16-bit DMA transfers, so it only advances when
   a word has actually been fetched, and it fires on underflow. */
static void
sensation_visdac_count_word(sensation_t *dev)
{
    dev->visdac_count--;

    if (dev->visdac_count < 0) {
        dev->visdac_count = ((dev->visdac_regs[0x0e] << 8) | dev->visdac_regs[0x0c]);
        dev->visdac_ctrl |= 0x04;
        if (dev->visdac_ctrl & 0x02) {
            sensation_log(dev->log, "VISDAC IRQ fired\n");
            dev->visdac_irq_status = 1;
            picint(1 << dev->visdac_irq);
        }
    }
}

static uint32_t
sensation_visdac_dmaread(sensation_t *dev, UNUSED(int channel))
{
    uint32_t ret = 0;

    if (dev->visdac_dma_ff) {
        ret = (dev->visdac_dma_data & 0xff00) >> 8;
        ret |= (dev->visdac_dma_data & 0xffff0000);
    } else {
        dev->visdac_dma_data = dma_channel_read(dev->visdac_dma);

        if (dev->visdac_dma_data == DMA_NODATA) {
            sensation_log(dev->log, "VISDAC DMA: no data!\n");
            dev->visdac_dma_nodata = 1;
            return DMA_NODATA;
        } else
            dev->visdac_dma_nodata = 0;

        sensation_visdac_count_word(dev);

        ret = dev->visdac_dma_data & 0xff;
    }

    dev->visdac_dma_ff = !dev->visdac_dma_ff;

    return ret;
}

static void
sensation_visdac_updatefreq(sensation_t *dev)
{
    uint8_t rate = ((dev->visdac_mode >> 5) & 0x03);
    sensation_log(dev->log, "VISDAC frequency update: val %02X\n", rate);

    switch (rate) {
        case 0x00: /* 44KHz */
            dev->visdac_freq = 44100;
            break;
        case 0x01: /* 22KHz */
            dev->visdac_freq = 22050;
            break;
        case 0x02: /* 11KHz */
            dev->visdac_freq = 11025;
            break;
        case 0x03: /* 5.0125KHz? VISBIOS.DOC mentions this sample rate being supported */
            dev->visdac_freq = 5012;
            break;
        default:
            break;
    }

    sensation_log(dev->log, "VISDAC frequency set to %i\n", dev->visdac_freq);
    dev->visdac_timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) dev->visdac_freq));
    sound_source_set_rate(dev->src_visdac, dev->visdac_freq);
}

static void
sensation_visdac_poll(void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    if (dev->visdac_timer_latch) {
        /* Re-phase the timer when it starts or its period changes: on a period
           equal to the output rate, at a phase where this timer and the sound
           poll timer are due on the same integer timestamp, they swap order on
           every tick, which makes the VisDAC update write two samples, then
           none. */
        if (dev->visdac_timer_latch != dev->visdac_timer_latch_cur) {
            dev->visdac_timer_latch_cur = dev->visdac_timer_latch;
            timer_advance_u64(&dev->visdac_timer_count,
                              sound_poll_offset_delay(&dev->visdac_timer_count, dev->visdac_timer_latch));
        } else
            timer_advance_u64(&dev->visdac_timer_count, dev->visdac_timer_latch);
    } else
        timer_advance_u64(&dev->visdac_timer_count, (uint64_t) ((double) TIMER_USEC * 1000));

    sensation_visdac_update(dev);

    if (dev->visdac_mode & 0x10) {

        int32_t temp;
        uint8_t format;

        format = (dev->visdac_mode & 0x88);

        switch (format) {
            case 0x80: /* 8-bit Mono PCM */
                dev->visdac_out_l = dev->visdac_out_r = (int16_t) ((sensation_visdac_dmaread(dev, dev->visdac_dma) ^ 0x80) << 8);
                if (dev->visdac_dma_nodata) {
                    dev->visdac_out_l = dev->visdac_out_r = 0;
                }
                break;
            case 0x00: /* 8-bit Stereo PCM */
                dev->visdac_out_l = (int16_t) ((sensation_visdac_dmaread(dev, dev->visdac_dma) ^ 0x80) << 8);
                dev->visdac_out_r = (int16_t) ((sensation_visdac_dmaread(dev, dev->visdac_dma) ^ 0x80) << 8);
                if (dev->visdac_dma_nodata) {
                    dev->visdac_out_l = dev->visdac_out_r = 0;
                }
                break;
            case 0x88: /* 16-bit Mono PCM */
                temp = (int32_t) sensation_visdac_dmaread(dev, dev->visdac_dma);
                dev->visdac_out_l = dev->visdac_out_r = (int16_t) ((sensation_visdac_dmaread(dev, dev->visdac_dma) << 8) | temp);
                if (dev->visdac_dma_nodata) {
                    dev->visdac_out_l = dev->visdac_out_r = 0;
                }
                break;
            case 0x08: /* 16-bit Stereo PCM */
                temp = (int32_t) sensation_visdac_dmaread(dev, dev->visdac_dma);
                dev->visdac_out_l = (int16_t) ((sensation_visdac_dmaread(dev, dev->visdac_dma) << 8) | temp);
                temp = (int32_t) sensation_visdac_dmaread(dev, dev->visdac_dma);
                dev->visdac_out_r = (int16_t) ((sensation_visdac_dmaread(dev, dev->visdac_dma) << 8) | temp);
                if (dev->visdac_dma_nodata) {
                    dev->visdac_out_l = dev->visdac_out_r = 0;
                }
                break;
            default:
                break;
        }
        if (dev->wave_vol_l == 0)
            dev->visdac_out_l = 0;
        else
            dev->visdac_out_l = (int16_t) ((dev->visdac_out_l * dev->wave_vol_l) >> 16);
        if (dev->wave_vol_r == 0)
            dev->visdac_out_r = 0;
        else
            dev->visdac_out_r = (int16_t) ((dev->visdac_out_r * dev->wave_vol_r) >> 16);
    } else {
        dev->visdac_out_l = dev->visdac_out_r = 0;
    }
}

void
sensation_update_mma_irq_status(sensation_t *dev)
{
    uint8_t interrupt = 0;

    if (!(dev->sensation_mma_regs[0][8] & 0x10) && (dev->sensation_mma_status & 0x10)) /*Timer 0*/
        interrupt = 1;
    if (!(dev->sensation_mma_regs[0][8] & 0x20) && (dev->sensation_mma_status & 0x20)) /*Timer 1*/
        interrupt = 1;
    if (!(dev->sensation_mma_regs[0][8] & 0x40) && (dev->sensation_mma_status & 0x40)) /*Timer 2*/
        interrupt = 1;
    if (!(dev->sensation_mma_regs[0][0xd] & 0x01) && (dev->sensation_mma_status & 0x04))
        interrupt = 1;
    if (!(dev->sensation_mma_regs[0][0xd] & 0x04) && (dev->sensation_mma_status & 0x08))
        interrupt = 1;
    if (!(dev->sensation_mma_regs[0][0xd] & 0x10) && (dev->sensation_mma_status & 0x80))
        interrupt = 1;
    if ((dev->sensation_mma_status & 0x01) && !(dev->sensation_mma_regs[0][0xc] & 2))
        interrupt = 1;
    if ((dev->sensation_mma_status & 0x02) && !(dev->sensation_mma_regs[1][0xc] & 2))
        interrupt = 1;

    if (interrupt && !dev->mma_irq_status) {
        picint(1 << dev->mma_irq);
        dev->mma_irq_status = 1;
    }
    else if (!interrupt && dev->mma_irq_status) {
        picintc(1 << dev->mma_irq);
        dev->mma_irq_status = 0;
    }
}

static void
sensation_getsamp_dma(sensation_t *dev, int channel, uint8_t reg9)
{
    int       dma_dat;
    const int bytes = mma_play_bytes(reg9, dev->sensation_mma_regs[channel][0xc]);

    dev->finish_dma = 0;

    /* room for a whole sample (8-bit too), and a DMA channel with
       nothing to give ends a fill loop as a full FIFO does. */
    if ((((dev->sensation_mma_fifo_end[channel] - dev->sensation_mma_fifo_start[channel]) & 255) + bytes) > 128) {
        dev->finish_dma = 1;
        return;
    }

    dma_set_drq(dev->mma_dma, 1);
    dma_dat = dma_channel_read(dev->mma_dma);
    if (dma_dat == DMA_NODATA) {
        dev->finish_dma = 1;
        return;
    }

    dev->sensation_mma_fifo[channel][dev->sensation_mma_fifo_end[channel]] = dma_dat;
    dev->sensation_mma_fifo_end[channel] = (dev->sensation_mma_fifo_end[channel] + 1) & 255;
    if (bytes == 2) {
        dma_dat = dma_channel_read(dev->mma_dma);
        if (dma_dat == DMA_NODATA)
            return;
        dev->sensation_mma_fifo[channel][dev->sensation_mma_fifo_end[channel]] = dma_dat;
        dev->sensation_mma_fifo_end[channel]                                   = (dev->sensation_mma_fifo_end[channel] + 1) & 255;
    }
    /* the FIFO flag is a latch that only a status read clears. Were
       it dropped here, the IRQ could fall before the CPU takes it (a lost,
       spurious interrupt on the 8259), and Tandy's driver would wait on. */
    if (((dev->sensation_mma_fifo_end[channel] - dev->sensation_mma_fifo_start[channel]) & 255) >= dev->sensation_mma_intpos[channel])
        dma_set_drq(dev->mma_dma, 0);
}

static int
sensation_mma_adpcm_interleaved(const sensation_t *dev, uint8_t reg9)
{
    return (reg9 & MMA_R9_PLAY) && !(reg9 & MMA_R9_PCM) &&
           (dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV);
}

static void
sensation_mma_adpcm_dma(sensation_t *dev, uint8_t reg9)
{
    if (!(dev->sensation_mma_regs[0][0xc] & dev->sensation_mma_regs[1][0xc] & MMA_RC_ENB))
        return;

    /* Keep the byte order across DMA block boundaries. */
    for (int i = 0; i < 256; i++) {
        sensation_getsamp_dma(dev, dev->play_dma_channel, reg9);
        if (dev->finish_dma)
            break;
        dev->play_dma_channel ^= 1;
    }
}

/* the MMA's recording (ADC). A channel records while GO is set with
   P/R clear (interleaved, channel 1 follows channel 0's P/R, FREQ and GO).
   Its samples go into the channel's FIFO in its data format; with ENB the
   DMA takes them out (alternating channels by sample when interleaved), or
   the CPU reads them from register 0Bh. The FIFO flag rises as more than
   the FIFO INT level come to wait; a full FIFO drops samples and sets OV. */
static int
sensation_mma_fifo_fill(const sensation_t *dev, int ch)
{
    return (dev->sensation_mma_fifo_end[ch] - dev->sensation_mma_fifo_start[ch]) & 255;
}

static void
sensation_mma_rec_flags(sensation_t *dev)
{
    for (int ch = 0; ch < 2; ch++) {
        int above;

        if (!dev->rec_on[ch])
            continue;
        /* The flag rises as the FIFO passes the level, not again while it
           stays above: drivers read the status (clearing it) and leave the
           FIFO to the DMA, and a flag raised anew at every sample made an
           interrupt with nothing to say every sample period. */
        above = sensation_mma_fifo_fill(dev, ch) > mma_rec_fifo_level(dev->sensation_mma_regs[ch][0xc]);
        if (above && !dev->rec_above[ch])
            dev->sensation_mma_status |= (1 << ch);
        else if (!above)
            dev->sensation_mma_status &= ~(1 << ch);
        dev->rec_above[ch] = above;
    }
    sensation_update_mma_irq_status(dev);
}

static uint8_t
sensation_mma_fifo_read(sensation_t *dev, int ch)
{
    uint8_t ret;

    /* Only a recording channel gives its FIFO to the CPU; a playing one
       reads back the register as before, so a stray read cannot take a
       byte of a 12-bit pair from the playback FIFO. */
    if (dev->sensation_mma_regs[ch][9] & MMA_R9_PLAY)
        return dev->sensation_mma_regs[ch][0xb];
    if (!sensation_mma_fifo_fill(dev, ch))
        return 0x00;

    ret                                = dev->sensation_mma_fifo[ch][dev->sensation_mma_fifo_start[ch]];
    dev->sensation_mma_fifo_start[ch] = (dev->sensation_mma_fifo_start[ch] + 1) & 255;
    sensation_mma_rec_flags(dev);

    return ret;
}

/* Whether channel ch records, and the host's input open while any does. */
static void
sensation_mma_rec_update(sensation_t *dev)
{
    const uint8_t r9_0 = dev->sensation_mma_regs[0][9];
    const int     ilv  = dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV;
    int           on[2];

    on[0] = ((r9_0 & (MMA_R9_RST | MMA_R9_PLAY | MMA_R9_GO)) == MMA_R9_GO);
    if (ilv)
        on[1] = on[0];
    else
        on[1] = ((dev->sensation_mma_regs[1][9] & (MMA_R9_RST | MMA_R9_PLAY | MMA_R9_GO)) == MMA_R9_GO);

    for (int ch = 0; ch < 2; ch++) {
        if (on[ch] && !dev->rec_on[ch]) {
            dev->rec_count[ch] = mma_sample_period(dev->sensation_mma_regs[ilv ? 0 : ch][9]);
            mma_rec_adpcm_reset(&dev->rec, ch);
            dev->rec_above[ch] = 0;
            dev->rec_dma_ch   = 0;
            dev->rec_dma_byte = 0;
        } else if (!on[ch] && dev->rec_on[ch])
            dev->sensation_mma_status &= ~(1 << ch);
        dev->rec_on[ch] = on[ch];
    }

    mma_rec_input(&dev->rec, on[0] || on[1]);
    if (!on[0] && !on[1])
        sensation_update_mma_irq_status(dev);
}

/* The ADC's input for a channel: the host's input, left on channel 0 and
   right on channel 1. Which of the VIS mixer's sources (mic, line, CD...)
   reach the MMA's ADC, and through which MB87077 volume, is unknown. */
static int
sensation_mma_rec_source(sensation_t *dev, int ch)
{
    return ch ? dev->rec.r : dev->rec.l;
}

static void
sensation_mma_rec_push(sensation_t *dev, int ch, uint8_t reg9)
{
    uint8_t   bytes[2];
    const int n = mma_rec_encode(&dev->rec, ch, sensation_mma_rec_source(dev, ch), reg9,
                                 dev->sensation_mma_regs[ch][0xc], bytes);

    for (int i = 0; i < n; i++) {
        if (sensation_mma_fifo_fill(dev, ch) >= 128) {
            dev->sensation_mma_status |= 0x80; /* overrun */
            break;
        }
        dev->sensation_mma_fifo[ch][dev->sensation_mma_fifo_end[ch]] = bytes[i];
        dev->sensation_mma_fifo_end[ch]                              = (dev->sensation_mma_fifo_end[ch] + 1) & 255;
    }
}

/* One byte from a channel's FIFO to the DMA; 0 when the DMA takes none. */
static int
sensation_mma_rec_dma_byte(sensation_t *dev, int ch)
{
    if (!sensation_mma_fifo_fill(dev, ch))
        return 0;
    if (dma_channel_write(dev->mma_dma, dev->sensation_mma_fifo[ch][dev->sensation_mma_fifo_start[ch]]) == DMA_NODATA)
        return 0;
    dev->sensation_mma_fifo_start[ch] = (dev->sensation_mma_fifo_start[ch] + 1) & 255;
    return 1;
}

static void
sensation_mma_rec_dma(sensation_t *dev, int ch)
{
    const int ilv = (ch == 0) && (dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV);

    if (!(dev->sensation_mma_regs[ch][0xc] & MMA_RC_ENB))
        return;

    dma_set_drq(dev->mma_dma, 1);
    if (ilv) {
        const int unit = mma_rec_unit(dev->sensation_mma_regs[0][9], dev->sensation_mma_regs[0][0xc]);

        for (;;) {
            const int c = dev->rec_dma_ch;

            /* A unit only starts when both channels have one waiting. */
            if (!dev->rec_dma_byte && ((sensation_mma_fifo_fill(dev, c) < unit) || (sensation_mma_fifo_fill(dev, c ^ 1) < unit)))
                break;
            if (!sensation_mma_rec_dma_byte(dev, c))
                break;
            if (++dev->rec_dma_byte >= unit) {
                dev->rec_dma_byte = 0;
                dev->rec_dma_ch ^= 1;
            }
        }
    } else
        while (sensation_mma_rec_dma_byte(dev, ch))
            ;
    if (!sensation_mma_fifo_fill(dev, ch))
        dma_set_drq(dev->mma_dma, 0);
}

static void
sensation_mma_rec_tick(sensation_t *dev, int ch)
{
    const int     ilv  = (ch == 0) && (dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV);
    const uint8_t reg9 = dev->sensation_mma_regs[ch][9];

    /* Both channels sample the same input frame; channel 0 moves it on, or
       channel 1 when it records alone. */
    if ((ch == 0) || !dev->rec_on[0])
        mma_rec_next_frame(&dev->rec, 1000000.0 / (mma_sample_period(reg9) * 1.88964));

    sensation_mma_rec_push(dev, ch, reg9);
    if (ilv)
        sensation_mma_rec_push(dev, 1, reg9);

    sensation_mma_rec_dma(dev, ch);
    sensation_mma_rec_flags(dev);
}

/* The mixer registers: set 0 is CD (channels 0/1) and MIDI (2/3), set 1 is
   wave (0/1) and mic/line/phone (2/3). Each channel has a single volume
   register; bit 2 of the index selects whether a data write also unmutes the
   channel (index 4-7) or mutes it (index 0-3), and both indexes read back the
   same volume. Bit 2 of the index register reads back as the selected
   channel's unmute state. VISBIOS and the VIS firmware mute or unmute a
   channel by writing its current volume back through index 0-3 or 4-7, and
   save and restore the mute state through the index register while ramping
   the volume around DAC rate changes. */
static void
sensation_visdac_update_mixer(sensation_t *dev)
{
    const uint8_t *r0 = dev->visdac_iregs0;
    const uint8_t *r1 = dev->visdac_iregs1;
    const uint8_t  m0 = dev->visdac_imute[0];
    const uint8_t  m1 = dev->visdac_imute[1];

    dev->cd_vol_l   = (m0 & 0x01) ? 0 : visdac_vols_6bits[r0[4] & 0x3f];
    dev->cd_vol_r   = (m0 & 0x02) ? 0 : visdac_vols_6bits[r0[5] & 0x3f];
    dev->fm_vol_l   = (m0 & 0x04) ? 0 : visdac_vols_6bits[r0[6] & 0x3f];
    dev->fm_vol_r   = (m0 & 0x08) ? 0 : visdac_vols_6bits[r0[7] & 0x3f];
    dev->wave_vol_l = (m1 & 0x01) ? 0 : visdac_vols_6bits[r1[4] & 0x3f];
    dev->wave_vol_r = (m1 & 0x02) ? 0 : visdac_vols_6bits[r1[5] & 0x3f];
}

static void
sensation_visdac_iwrite(sensation_t *dev, int set, uint8_t index, uint8_t val)
{
    uint8_t *iregs = set ? dev->visdac_iregs1 : dev->visdac_iregs0;
    uint8_t  chan  = index & 0x03;

    index &= 0x0f;
    if (index < 8) {
        iregs[chan] = iregs[chan | 0x04] = val;
        if (index & 0x04)
            dev->visdac_imute[set] &= ~(1 << chan);
        else
            dev->visdac_imute[set] |= (1 << chan);
        sensation_visdac_update_mixer(dev);
    } else
        iregs[index] = val;
}

static uint8_t
sensation_visdac_iindex_read(sensation_t *dev, int set, uint8_t index)
{
    if ((index & 0x0f) < 8) {
        index &= ~0x04;
        if (!(dev->visdac_imute[set] & (1 << (index & 0x03))))
            index |= 0x04;
    }

    return index;
}

void
sensation_visdac_write(uint16_t port, uint8_t val, void *priv)
{
    sensation_t *visdac = (sensation_t *) priv;

    sensation_log(visdac->log, "[%04X:%08X] Sensation VISDAC Write: port = %02X, val = %02X\n", CS, cpu_state.pc, port, val);

    switch (port & 0xF) {
        case 0x00: /* Mode/Enable register */
            visdac->visdac_regs[0x00] = val;
            /* A mode change discards any half-consumed DMA word. */
            if (visdac->visdac_mode != val)
                visdac->visdac_dma_ff = 0;
            visdac->visdac_mode = val;
            sensation_visdac_updatefreq(visdac);
            if (!(visdac->visdac_mode & 0x10)) {
                sensation_log(visdac->log, "VISDAC timer disable\n");
                timer_disable(&visdac->visdac_timer_count);
                visdac->visdac_out_l = visdac->visdac_out_r = 0;
            }
            if (visdac->visdac_mode & 0x10) {
                sensation_log(visdac->log, "VISDAC timer enable\n");
                visdac->visdac_timer_latch_cur = 0;
                if (visdac->visdac_timer_latch)
                    timer_set_delay_u64(&visdac->visdac_timer_count, visdac->visdac_timer_latch);
                else
                    timer_set_delay_u64(&visdac->visdac_timer_count, (uint64_t) ((double) TIMER_USEC * 1000));
            }
            break;
        case 0x01:
            visdac->visdac_regs[0x01] = val;
            break;
        case 0x02: /* Indirect register set 0 data */
            visdac->visdac_regs[0x02] = val;
            sensation_visdac_iwrite(visdac, 0, visdac->visdac_regs[0x03], val);
            break;
        case 0x03: /* Indirect register set 0 index */
            visdac->visdac_regs[0x03] = val;
            break;
        case 0x04: /* Indirect register set 1 data */
            visdac->visdac_regs[0x04] = val;
            sensation_visdac_iwrite(visdac, 1, visdac->visdac_regs[0x05], val);
            break;
        case 0x05: /* Indirect register set 1 index */
            visdac->visdac_regs[0x05] = val;
            break;
        case 0x06:
            visdac->visdac_regs[0x06] = val;
            break;
        case 0x07: /* Mixer Source Select */
            /* Known valid source values:
             * 0x08 = Mic
             * 0x09 = Line
             * 0x0A = CD
             * 0x0B = Wave
             * 0x0C = Phone
             * 0x0E = MMA Wave (written when the MMA DAC is in use under Win3.1)
             *
             * 0x07 and 0x0F are written to this register during POST but seem unused by the drivers
             */
            visdac->visdac_regs[0x07] = val;
            break;
        case 0x08: /* Mixer Crossover Control */
            /* Connects the selected source's left/right channels to the left and/or right speakers
             * Any combination of the below values can be used:
             * 0x05 = Route left channel to left speaker
             * 0x10 = Route right channel to left speaker
             * 0x28 = Route left channel to right speaker
             * 0x42 = Route right channel to right speaker
             */
            visdac->visdac_regs[0x08] = val;
            break;
        case 0x09: /* Control register */
            visdac->visdac_regs[0x09] = val;
            visdac->visdac_ctrl = val;
            break;
        case 0x0a:
            visdac->visdac_regs[0x0a] = val;
            break;
        case 0x0b:
            visdac->visdac_regs[0x0b] = val;
            break;
        case 0x0c: /* Sample Count Low Byte */
            visdac->visdac_regs[0x0c] = val;
            visdac->visdac_count = (visdac->visdac_regs[0x0e] << 8) | val;
            break;
        case 0x0d:
            visdac->visdac_regs[0x0d] = val;
            break;
        case 0x0e: /* Sample Count High Byte */
            visdac->visdac_regs[0x0e] = val;
            visdac->visdac_count = (val << 8) | visdac->visdac_regs[0x0c];
            break;
        case 0x0f:
            visdac->visdac_regs[0x0f] = val;
            break;
        default:
            break;
    }
}

void
sensation_mma_write(uint16_t addr, uint8_t val, void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    sensation_log(dev->log, "Sensation MMA Write: port = %02X, val = %02X\n", addr, val);

    switch (addr & 7) {
        case 0 ... 3:
            dev->opl.write(addr, val, dev->opl.priv);
            break;
        case 4:
        case 6:
            dev->sensation_mma_addr = val;
            break;
        case 5:
            if (dev->sensation_mma_addr >= 0xf)
                break;
            switch (dev->sensation_mma_addr) {
                case 0x2:
                    dev->sensation_mma.timer0_latch = (dev->sensation_mma.timer0_latch & 0xff00) | val;
                    break;
                case 0x3:
                    dev->sensation_mma.timer0_latch = (dev->sensation_mma.timer0_latch & 0xff) | (val << 8);
                    break;
                case 0x4:
                    dev->sensation_mma.timerbase_latch = (dev->sensation_mma.timerbase_latch & 0xf00) | val;
                    break;
                case 0x5:
                    dev->sensation_mma.timerbase_latch = (dev->sensation_mma.timerbase_latch & 0xff) | ((val & 0xf) << 8);
                    dev->sensation_mma.timer1_latch    = val >> 4;
                    break;
                case 0x6:
                    dev->sensation_mma.timer2_latch = (dev->sensation_mma.timer2_latch & 0xff00) | val;
                    break;
                case 0x7:
                    dev->sensation_mma.timer2_latch = (dev->sensation_mma.timer2_latch & 0xff) | (val << 8);
                    break;

                case 0x8:
                    if ((val & 1) && !(dev->sensation_mma_regs[0][8] & 1)) /*Reload timer 0*/
                        dev->sensation_mma.timer0_count = dev->sensation_mma.timer0_latch;

                    if ((val & 2) && !(dev->sensation_mma_regs[0][8] & 2)) /*Reload timer 1*/
                        dev->sensation_mma.timer1_count = dev->sensation_mma.timer1_latch;

                    if ((val & 4) && !(dev->sensation_mma_regs[0][8] & 4)) /*Reload timer 2*/
                        dev->sensation_mma.timer2_count = dev->sensation_mma.timer2_latch;

                    if ((val & 8) && !(dev->sensation_mma_regs[0][8] & 8)) /*Reload base timer*/
                        dev->sensation_mma.timerbase_count = dev->sensation_mma.timerbase_latch;
                    break;

                case 0x9:
                    dev->sensation_mma.voice_latch[0] = mma_sample_period(val);
                    if ((val & MMA_R9_RST) || ((val ^ dev->sensation_mma_regs[0][9]) & (MMA_R9_PCM | MMA_R9_PLAY))) {
                        mma_play_adpcm_reset(&dev->play_adpcm[0]);
                        dev->play_dma_channel = 0;
                        if (dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV)
                            mma_play_adpcm_reset(&dev->play_adpcm[1]);
                    }
                    if (val & MMA_R9_RST) {
                        dev->sensation_mma_enable[0]   = 0;
                        dev->sensation_mma_out[0]      = 0; /* no DC left behind */
                        dev->sensation_mma_fifo_end[0] = dev->sensation_mma_fifo_start[0] = 0;
                        dev->sensation_mma_status &= ~0x01;
                        sensation_update_mma_irq_status(dev);
                        dma_set_drq(dev->mma_dma, 0);
                    }
                    if ((val & MMA_R9_GO) && (val & MMA_R9_PLAY)) {
                        if ((dev->sensation_mma_regs[0][9] & (MMA_R9_GO | MMA_R9_PLAY)) != (MMA_R9_GO | MMA_R9_PLAY) ||
                            (val & MMA_R9_RST))
                            dev->sensation_mma.voice_count[0] = dev->sensation_mma.voice_latch[0];

                        if (sensation_mma_adpcm_interleaved(dev, val)) {
                            sensation_mma_adpcm_dma(dev, val);
                        } else if (dev->sensation_mma_regs[0][0xc] & MMA_RC_ENB) {
                            if (dev->sensation_mma_regs[0][0xc] & 0x80) {
                                dev->sensation_mma_enable[1]      = 1;
                                dev->sensation_mma.voice_count[1] = dev->sensation_mma.voice_latch[1];

                                while (((dev->sensation_mma_fifo_end[0] - dev->sensation_mma_fifo_start[0]) & 255) < 128) {
                                    sensation_getsamp_dma(dev, 0, val);
                                    sensation_getsamp_dma(dev, 1, val);
                                    if (dev->finish_dma)
                                        break;
                                }
                                if (((dev->sensation_mma_fifo_end[0] - dev->sensation_mma_fifo_start[0]) & 255) >= dev->sensation_mma_intpos[0]) {
                                    dev->sensation_mma_status &= ~0x01;
                                    sensation_update_mma_irq_status(dev);
                                    dma_set_drq(dev->mma_dma, 0);
                                }
                                if (((dev->sensation_mma_fifo_end[1] - dev->sensation_mma_fifo_start[1]) & 255) >= dev->sensation_mma_intpos[1]) {
                                    dev->sensation_mma_status &= ~0x02;
                                    sensation_update_mma_irq_status(dev);
                                    dma_set_drq(dev->mma_dma, 0);
                                }
                            } else {
                                while (((dev->sensation_mma_fifo_end[0] - dev->sensation_mma_fifo_start[0]) & 255) < 128) {
                                    sensation_getsamp_dma(dev, 0, val);
                                    if (dev->finish_dma)
                                        break;
                                }
                                if (((dev->sensation_mma_fifo_end[0] - dev->sensation_mma_fifo_start[0]) & 255) >= dev->sensation_mma_intpos[0]) {
                                    dev->sensation_mma_status &= ~0x01;
                                    sensation_update_mma_irq_status(dev);
                                    dma_set_drq(dev->mma_dma, 0);
                                }
                            }
                        }
                    }
                    dev->sensation_mma_enable[0] = val & 0x01;
                    break;

                case 0xb:
                    if (((dev->sensation_mma_fifo_end[0] - dev->sensation_mma_fifo_start[0]) & 255) < 128) {
                        dev->sensation_mma_fifo[0][dev->sensation_mma_fifo_end[0]] = val;
                        dev->sensation_mma_fifo_end[0]                             = (dev->sensation_mma_fifo_end[0] + 1) & 255;
                        if (((dev->sensation_mma_fifo_end[0] - dev->sensation_mma_fifo_start[0]) & 255) >= dev->sensation_mma_intpos[0]) {
                            dev->sensation_mma_status &= ~0x01;
                            sensation_update_mma_irq_status(dev);
                            dma_set_drq(dev->mma_dma, 0);
                        }
                    }
                    break;

                case 0xc:
                    dev->sensation_mma_intpos[0] = mma_rec_fifo_level(val); /* (7 - level) * 16, as the SDTK */
                    break;

                case 0xd:
                    dev->sensation_midi_ctrl = val & 0x3f;

                    if ((dev->sensation_midi_ctrl & 0x0f) != 0x0f) {
                        if ((dev->sensation_midi_ctrl & 0x0f) == 0x00) {
                            dev->uart_out  = 0;
                            dev->uart_in   = 0;
                            dev->midi_w    = 0;
                            dev->midi_r    = 0;
                            dev->midi_used = 0;
                            dev->sensation_mma_status &= ~0x8c;
                        } else {
                            if (dev->sensation_midi_ctrl & 0x01)
                                dev->uart_in = 1;
                            if (dev->sensation_midi_ctrl & 0x04)
                                dev->uart_out = 1;
                            if (dev->sensation_midi_ctrl & 0x02) {
                                dev->uart_in   = 0;
                                dev->midi_w    = 0;
                                dev->midi_r    = 0;
                                dev->midi_used = 0;
                            }
                            if (dev->sensation_midi_ctrl & 0x08)
                                dev->uart_out = 0;
                            dev->sensation_mma_status &= ~0x80;
                        }
                    } else
                        dev->sensation_mma_status &= ~0x8c;

                    if (!dev->uart_out) {
                        midi_tx_reset(&dev->midi_tx);
                        dev->sensation_mma_status &= ~0x08;
                    }
                    sensation_update_mma_irq_status(dev);
                    break;

                case 0xe:
                    if (dev->uart_out) {
                        midi_tx_write(&dev->midi_tx, val);

                        dev->sensation_mma_status &= ~0x08;
                        sensation_update_mma_irq_status(dev);
                    }
                    break;

                default:
                    break;
            }
            if (dev->sensation_mma_addr < 0xe)
                dev->sensation_mma_regs[0][dev->sensation_mma_addr] = val;
            if ((dev->sensation_mma_addr == 0x9) || (dev->sensation_mma_addr == 0xc))
                sensation_mma_rec_update(dev);
            sensation_mma_follow_rate(dev);
            break;
        case 7:
            if (dev->sensation_mma_addr >= 0xe)
                break;
            switch (dev->sensation_mma_addr) {
                case 0x9:
                    sensation_mma_update(dev);
                    dev->sensation_mma.voice_latch[1] = mma_sample_period(val);
                    if ((val & MMA_R9_RST) ||
                        (!(dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV) &&
                         ((val ^ dev->sensation_mma_regs[1][9]) & (MMA_R9_PCM | MMA_R9_PLAY))))
                        mma_play_adpcm_reset(&dev->play_adpcm[1]);
                    if (val & MMA_R9_RST) {
                        dev->sensation_mma_enable[1]   = 0;
                        dev->sensation_mma_out[1]      = 0; /* no DC left behind */
                        dev->sensation_mma_fifo_end[1] = dev->sensation_mma_fifo_start[1] = 0;
                        dev->sensation_mma_status &= ~0x02;
                        sensation_update_mma_irq_status(dev);
                        dma_set_drq(dev->mma_dma, 0);
                    }
                    if ((val & MMA_R9_GO) && (val & MMA_R9_PLAY)) {
                        if ((dev->sensation_mma_regs[1][9] & (MMA_R9_GO | MMA_R9_PLAY)) != (MMA_R9_GO | MMA_R9_PLAY) ||
                            (val & MMA_R9_RST))
                            dev->sensation_mma.voice_count[1] = dev->sensation_mma.voice_latch[1];

                        if ((dev->sensation_mma_regs[1][0xc] & MMA_RC_ENB) &&
                            !sensation_mma_adpcm_interleaved(dev, dev->sensation_mma_regs[0][9])) {
                            while (((dev->sensation_mma_fifo_end[1] - dev->sensation_mma_fifo_start[1]) & 255) < 128) {
                                sensation_getsamp_dma(dev, 1, val);
                                if (dev->finish_dma)
                                    break;
                            }
                        }
                    }
                    dev->sensation_mma_enable[1] = val & 0x01;
                    break;

                case 0xb:
                    if (((dev->sensation_mma_fifo_end[1] - dev->sensation_mma_fifo_start[1]) & 255) < 128) {
                        dev->sensation_mma_fifo[1][dev->sensation_mma_fifo_end[1]] = val;
                        dev->sensation_mma_fifo_end[1]                             = (dev->sensation_mma_fifo_end[1] + 1) & 255;
                        if (((dev->sensation_mma_fifo_end[1] - dev->sensation_mma_fifo_start[1]) & 255) >= dev->sensation_mma_intpos[1]) {
                            dev->sensation_mma_status &= ~0x02;
                            sensation_update_mma_irq_status(dev);
                            dma_set_drq(dev->mma_dma, 0);
                        }
                    }
                    break;

                case 0xc:
                    dev->sensation_mma_intpos[1] = mma_rec_fifo_level(val); /* (7 - level) * 16, as the SDTK */
                    break;

                default:
                    break;
            }
            dev->sensation_mma_regs[1][dev->sensation_mma_addr] = val;
            if ((dev->sensation_mma_addr == 0x9) || (dev->sensation_mma_addr == 0xc))
                sensation_mma_rec_update(dev);
            sensation_mma_follow_rate(dev);
            break;

        default:
            break;
    }
}

static uint8_t
sensation_visdac_read(uint16_t port, void *priv)
{
    sensation_t *visdac = (sensation_t *) priv;

    uint8_t ret;
    ret = 0xff;

    switch (port & 0xF) {
        case 0x00:
            visdac->visdac_irq_status = 0;
            picintc(1 << visdac->visdac_irq);
            visdac->visdac_ctrl &= ~4;
            ret = visdac->visdac_mode;
            break;
        case 0x01:
            ret = visdac->visdac_regs[0x01];
            break;
        case 0x02:
            ret = visdac->visdac_iregs0[visdac->visdac_regs[0x03] & 0x0f];
            break;
        case 0x03:
            ret = sensation_visdac_iindex_read(visdac, 0, visdac->visdac_regs[0x03]);
            break;
        case 0x04:
            ret = visdac->visdac_iregs1[visdac->visdac_regs[0x05] & 0x0f];
            break;
        case 0x05:
            ret = sensation_visdac_iindex_read(visdac, 1, visdac->visdac_regs[0x05]);
            break;
        case 0x06:
            ret = visdac->visdac_regs[0x06];
            break;
        case 0x07:
            ret = visdac->visdac_regs[0x07];
            break;
        case 0x08:
            ret = visdac->visdac_regs[0x08];
            break;
        case 0x09:
            ret = visdac->visdac_ctrl;
            visdac->visdac_irq_status = 0;
            picintc(1 << visdac->visdac_irq);
            visdac->visdac_ctrl &= ~4;
            break;
        case 0x0a:
            ret = visdac->visdac_regs[0x0a];
            break;
        case 0x0b:
            ret = visdac->visdac_regs[0x0b];
            break;
        case 0x0c:
            ret = visdac->visdac_count & 0xFF;
            break;
        case 0x0d:
            ret = visdac->visdac_regs[0x0d];
            break;
        case 0x0e:
            ret = visdac->visdac_count >> 8;
            break;
        case 0x0f:
            ret = visdac->visdac_regs[0x0f];
            break;
        default:
            break;
    }
    sensation_log(visdac->log, "[%04X:%08X] Sensation VISDAC Read: port = %02X, ret = %02X\n", CS, cpu_state.pc, port, ret);
    return ret;
}

uint8_t
sensation_mma_read(uint16_t addr, void *priv)
{
    sensation_t *dev = (sensation_t *) priv;
    uint8_t   temp   = 0;

    switch (addr & 7) {
        case 0 ... 3:
            temp = dev->opl.read(addr, dev->opl.priv);
            break;
        case 4:
        case 6:
            temp = dev->sensation_mma_status;
            dev->sensation_mma_status &= ~0xf3;
            sensation_update_mma_irq_status(dev);
            break;
        case 5:
            if (dev->sensation_mma_addr >= 0xf) {
                temp = 0xff;
                break;
            }
            switch (dev->sensation_mma_addr) {
                case 6: /*Timer 2 low*/
                    dev->sensation_mma.timer2_read = dev->sensation_mma.timer2_count;
                    dev->sensation_mma_status |= 0x40;
                    temp = dev->sensation_mma.timer2_read & 0xff;
                    break;
                case 7: /*Timer 2 high*/
                    temp = dev->sensation_mma.timer2_read >> 8;
                    break;

                case 0xb: /* PCM data (the record FIFO) */
                    temp = sensation_mma_fifo_read(dev, 0);
                    break;

                case 0xe:
                    temp = 0;
                    if (dev->uart_in) {
                        temp = dev->midi_queue[dev->midi_r];
                        if (dev->midi_r != dev->midi_w) {
                            dev->midi_r++;
                            dev->midi_r &= 0x0f;
                            if (dev->midi_used > 0)
                                dev->midi_used--;
                        }
                        dev->sensation_mma_status &= ~0x04;
                        sensation_update_mma_irq_status(dev);
                    }
                    break;

                default:
                    temp = dev->sensation_mma_regs[0][dev->sensation_mma_addr];
                    break;
            }
            break;
        case 7:
            if (dev->sensation_mma_addr >= 0xe)
                temp = 0xff;
            else if (dev->sensation_mma_addr == 0xb) /* PCM data (the record FIFO) */
                temp = sensation_mma_fifo_read(dev, 1);
            else
                temp = dev->sensation_mma_regs[1][dev->sensation_mma_addr];
            break;
        default:
            break;
    }
    sensation_log(dev->log, "Sensation MMA Read: port = %02X, ret = %02X\n", addr, temp);
    return temp;
}

void
sensation_mma_update(sensation_t *dev)
{
    for (; dev->pos < SOUND_CLOCK(dev->clock_mma, sound_pos_global); dev->pos++) {
        dev->mma_buffer[0][dev->pos] = dev->mma_buffer[1][dev->pos] = 0;

        if (dev->sensation_mma_regs[0][9] & 0x20)
            dev->mma_buffer[0][dev->pos] += dev->sensation_mma_out[0] / 2;
        if (dev->sensation_mma_regs[0][9] & 0x40)
            dev->mma_buffer[1][dev->pos] += dev->sensation_mma_out[0] / 2;

        if (dev->sensation_mma_regs[1][9] & 0x20)
            dev->mma_buffer[0][dev->pos] += dev->sensation_mma_out[1] / 2;
        if (dev->sensation_mma_regs[1][9] & 0x40)
            dev->mma_buffer[1][dev->pos] += dev->sensation_mma_out[1] / 2;
    }
}

static void
sensation_mma_play_sample(sensation_t *dev, int channel, uint8_t reg9)
{
    const uint8_t regc  = dev->sensation_mma_regs[channel][0xc];
    const int     start = dev->sensation_mma_fifo_start[channel];
    int           bytes = mma_play_bytes(reg9, regc);

    /* Hold the last sample while waiting for more FIFO data. */
    if (sensation_mma_fifo_fill(dev, channel) < bytes)
        return;

    const uint8_t b0 = dev->sensation_mma_fifo[channel][start];

    if (reg9 & MMA_R9_PCM) {
        const uint8_t b1 = dev->sensation_mma_fifo[channel][(start + 1) & 255];

        dev->sensation_mma_out[channel] = mma_play_decode(regc, dev->rec.offset8, b0, b1);
    } else {
        bytes = mma_play_adpcm_decode(&dev->play_adpcm[channel], b0, &dev->sensation_mma_out[channel]);
    }

    dev->sensation_mma_fifo_start[channel] = (start + bytes) & 255;
}

static void
sensation_mma_poll(sensation_t *dev, int channel, int interleaved)
{
    const uint8_t reg9_ch0 = dev->sensation_mma_regs[0][9];
    const int     control  = ((dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV) &&
                              ((reg9_ch0 & (MMA_R9_GO | MMA_R9_PLAY)) == (MMA_R9_GO | MMA_R9_PLAY))) ? 0 : channel;
    const uint8_t reg9     = dev->sensation_mma_regs[control][9];
    const uint8_t regc     = dev->sensation_mma_regs[channel][0xc];

    sensation_mma_update(dev);

    if (interleaved) {
        /* A short DMA block can leave only one channel with a new byte. */
        if (sensation_mma_fifo_fill(dev, 0) && sensation_mma_fifo_fill(dev, 1)) {
            sensation_mma_play_sample(dev, 0, reg9);
            sensation_mma_play_sample(dev, 1, reg9);
        }
        sensation_mma_adpcm_dma(dev, reg9);
    } else {
        sensation_mma_play_sample(dev, channel, reg9);
        if (regc & MMA_RC_ENB) {
            for (int i = 0; i < 128; i++) {
                sensation_getsamp_dma(dev, channel, reg9);
                if (dev->finish_dma)
                    break;
            }
        }
    }

    for (int ch = channel; ch <= (interleaved ? 1 : channel); ch++) {
        if ((sensation_mma_fifo_fill(dev, ch) < dev->sensation_mma_intpos[ch]) && !(dev->sensation_mma_status & (1 << ch))) {
            dev->sensation_mma_status |= (1 << ch);
            sensation_update_mma_irq_status(dev);
        }
    }
}

void
sensation_mma_timer_poll(void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    /*A small timer period will result in hangs.*/
    timer_advance_u64(&dev->sensation_mma_timer_count, (uint64_t) ((double) TIMER_USEC * 1.88964));

    if (dev->sensation_midi_ctrl & 0x3f) {
        if ((dev->sensation_midi_ctrl & 0x3f) != 0x3f) {
            if (dev->uart_out && midi_tx_ready(&dev->midi_tx))
                dev->sensation_mma_status |= 0x08;
            if (dev->sensation_midi_ctrl & 0x10)
                dev->sensation_mma_status |= 0x80;
        }
        sensation_update_mma_irq_status(dev);
    }

    if (dev->sensation_mma_regs[0][8] & 0x01) /*Timer 0*/
    {
        dev->sensation_mma.timer0_count--;
        if (!dev->sensation_mma.timer0_count) {
            dev->sensation_mma.timer0_count = dev->sensation_mma.timer0_latch;
            dev->sensation_mma_status |= 0x10;
            sensation_update_mma_irq_status(dev);
        }
    }
    if (dev->sensation_mma_regs[0][8] & 0x08) /*Base timer*/
    {
        dev->sensation_mma.timerbase_count--;
        if (!dev->sensation_mma.timerbase_count) {
            dev->sensation_mma.timerbase_count = dev->sensation_mma.timerbase_latch;
            if (dev->sensation_mma_regs[0][8] & 0x02) /*Timer 1*/
            {
                dev->sensation_mma.timer1_count--;
                if (!dev->sensation_mma.timer1_count) {
                    dev->sensation_mma.timer1_count = dev->sensation_mma.timer1_latch;
                    dev->sensation_mma_status |= 0x20;
                    sensation_update_mma_irq_status(dev);
                }
            }
            if (dev->sensation_mma_regs[0][8] & 0x04) /*Timer 2*/
            {
                dev->sensation_mma.timer2_count--;
                if (!dev->sensation_mma.timer2_count) {
                    dev->sensation_mma.timer2_count = dev->sensation_mma.timer2_latch;
                    dev->sensation_mma_status |= 0x40;
                    sensation_update_mma_irq_status(dev);
                }
            }
        }
    }

    /* a recording channel samples instead (an interleaved pair on
       channel 0's clock). */
    const int adpcm_interleaved = sensation_mma_adpcm_interleaved(dev, dev->sensation_mma_regs[0][9]);

    if (dev->rec_on[0]) {
        if (--dev->rec_count[0] <= 0) {
            dev->rec_count[0] = mma_sample_period(dev->sensation_mma_regs[0][9]);
            sensation_mma_rec_tick(dev, 0);
        }
    } else if (dev->sensation_mma_enable[0]) {
        dev->sensation_mma.voice_count[0]--;
        if (!dev->sensation_mma.voice_count[0]) {
            dev->sensation_mma.voice_count[0] = dev->sensation_mma.voice_latch[0];
            sensation_mma_poll(dev, 0, adpcm_interleaved);
        }
    }
    if (dev->rec_on[1]) {
        if (!(dev->rec_on[0] && (dev->sensation_mma_regs[0][0xc] & MMA_RC_ILV)) && (--dev->rec_count[1] <= 0)) {
            dev->rec_count[1] = mma_sample_period(dev->sensation_mma_regs[1][9]);
            sensation_mma_rec_tick(dev, 1);
        }
    } else if (!adpcm_interleaved && dev->sensation_mma_enable[1]) {
        dev->sensation_mma.voice_count[1]--;
        if (!dev->sensation_mma.voice_count[1]) {
            dev->sensation_mma.voice_count[1] = dev->sensation_mma.voice_latch[1];
            sensation_mma_poll(dev, 1, 0);
        }
    }
}


/* The FM synthesizer, the MMA's sample playback and the VISDAC are streams
   of their own. */
static void
sensation_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    int32_t *opl_buf = dev->opl.update(dev->opl.priv);

    for (int c = 0; c < len * 2; c += 2) {
        buffer[c]     += (opl_buf[c] * dev->fm_vol_l) / 65536.0;
        buffer[c + 1] += (opl_buf[c + 1] * dev->fm_vol_r) / 65536.0;
    }

    dev->opl.reset_buffer(dev->opl.priv);
}

/* The MMA source runs at the rate of the channel that plays, set when the
   guest writes the channel's registers, before it starts playback. */
static void
sensation_mma_follow_rate(sensation_t *dev)
{
    const int ch     = (!dev->sensation_mma_enable[0] && dev->sensation_mma_enable[1]) ? 1 : 0;
    const int period = mma_sample_period(dev->sensation_mma_regs[ch][9]);

    if (period > 0)
        sound_source_set_rate(dev->src_mma, 1000000.0 / (period * 1.88964));
}

static void
sensation_get_mma_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    sensation_mma_update(dev);

    for (uint16_t c = 0; c < len * 2; c += 2) {
        int16_t l = (dev->mma_buffer[0][c >> 1] * dev->wave_vol_l) / 32768.0;
        int16_t r = (dev->mma_buffer[1][c >> 1] * dev->wave_vol_r) / 32768.0;

        if ((dev->sensation_mma_regs[0][9] & 0x60) == 0x40)
            l = r;
        if ((dev->sensation_mma_regs[0][9] & 0x60) == 0x20)
            r = l;

        buffer[c]     += l;
        buffer[c + 1] += r;
    }

    dev->pos = 0;
}

static void
sensation_get_visdac_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    sensation_visdac_update(dev);

    if (dev->visdac_mode & 0x10) {
        for (int c = 0; c < len * 2; c++)
            buffer[c] += dev->visdac_buffer[c];
    }

    dev->visdac_pos = 0;
}

static void
sensation_input_msg(void *priv, uint8_t *msg, uint32_t len)
{
    sensation_t *dev = (sensation_t *) priv;

    if (dev->sysex)
        return;

    if (dev->uart_in) {
        dev->sensation_mma_status |= 0x04;

        for (uint32_t i = 0; i < len; i++) {
            dev->midi_queue[dev->midi_w++] = msg[i];
            dev->midi_w &= 0x0f;
            dev->midi_used++;
        }

        sensation_update_mma_irq_status(dev);
    }
}

static int
sensation_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int abort)
{
    sensation_t *dev = (sensation_t *) priv;

    if (abort) {
        dev->sysex = 0;
        return 0;
    }
    dev->sysex = 1;
    for (uint32_t i = 0; i < len; i++) {
        if (dev->midi_used >= 15)
            return (len - i);
        dev->midi_queue[dev->midi_w++] = buffer[i];
        dev->midi_w &= 0x0f;
        dev->midi_used++;
    }
    dev->sysex = 0;
    return 0;
}

static int
sensation_input_remain(void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    return (16 - dev->midi_used);
}

void *
sensation_init(const device_t *info)
{
    sensation_t *dev = calloc(1, sizeof(sensation_t));

    dev->mma_irq = 5;
    dev->mma_dma = 3;
    /* The VIS firmware unmasks and services IRQ 7 for the DAC. */
    dev->visdac_irq = (info->local & SENSATION_TANDY_VIS) ? 7 : 5;
    dev->visdac_dma = 7;

    dev->log = log_open("SensationAud");

    /* Set up VIS DAC registers at 0x220-0x22F */
    io_sethandler(0x0220, 0x0010, sensation_visdac_read, NULL, NULL, sensation_visdac_write, NULL, NULL, dev);

    /* Set up MMA registers at 0x38C-0x38F */
    io_sethandler(0x388, 0x08, sensation_mma_read, NULL, NULL, sensation_mma_write, NULL, NULL, dev);
    dev->sensation_mma_enable[0] = 0;
    dev->sensation_mma_fifo_start[0] = dev->sensation_mma_fifo_end[0] = 0;

    fm_driver_get_ex(FM_YMF262, &dev->opl, 3);

    dev->visdac_freq = 44100;
    dev->visdac_timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) dev->visdac_freq));
    midi_tx_init(&dev->midi_tx, NULL, 1, NULL, NULL);
    timer_add(&dev->sensation_mma_timer_count, sensation_mma_timer_poll, dev, 1);
    timer_add(&dev->visdac_timer_count, sensation_visdac_poll, dev, 1);

    dev->src_snd = sound_source_add_stream(I_NORMAL, sensation_get_buffer, dev);
    sound_source_set_label(dev->src_snd, "FM");
    dev->clock   = sound_source_get_pos_ptr(dev->src_snd);
    dev->src_mma    = sound_source_add_stream(I_NORMAL, sensation_get_mma_buffer, dev);
    sound_source_set_label(dev->src_mma, "PCM");
    dev->clock_mma  = sound_source_get_pos_ptr(dev->src_mma);
    dev->src_visdac   = sound_source_add_stream(I_NORMAL, sensation_get_visdac_buffer, dev);
    sound_source_set_label(dev->src_visdac, "VISDAC");
    sound_source_set_rate(dev->src_visdac, dev->visdac_freq);
    dev->clock_visdac = sound_source_get_pos_ptr(dev->src_visdac);
    if (dev->opl.set_clock != NULL)
        dev->opl.set_clock(dev->opl.priv, dev->clock);
    dev->rec.offset8 = 1;
    sound_in_add_handler(mma_rec_put_buffer, &dev->rec);

    if (device_get_config_int("receive_input"))
        midi_in_handler(1, sensation_input_msg, sensation_input_sysex, sensation_input_remain, dev);

    /* Calculate attenuation values for the 6-bit volume control */
    double attenuation;
    for (uint8_t c = 0; c < 64; c++) {
        attenuation = -31.5;
        if (c & 0x01)
            attenuation += 0.5;
        if (c & 0x02)
            attenuation += 1.0;
        if (c & 0x04)
            attenuation += 2.0;
        if (c & 0x08)
            attenuation += 4.0;
        if (c & 0x10)
            attenuation += 8.0;
        if (c & 0x20)
            attenuation += 16.0;

        attenuation = pow(10, attenuation / 20);

        visdac_vols_6bits[c] = (int) (attenuation * 65536);
    }

    /* The MB87077s reset every channel to 0 dB (code 3Fh), enabled. Tandy's
       Windows driver only reads a channel's volume and writes it back to
       unmute it. */
    for (uint8_t c = 0; c < 8; c++)
        dev->visdac_iregs0[c] = dev->visdac_iregs1[c] = 0x3f;
    dev->visdac_imute[0] = dev->visdac_imute[1] = 0x00;
    sensation_visdac_update_mixer(dev);

    /* Set up audio filters */
    sound_set_cd_audio_filter(NULL, NULL);
    sound_set_cd_audio_filter(sensation_filter_cd_audio, dev);
    dev->line_mon = sound_line_monitor_add(sensation_line_gain, dev);

    mma_play_adpcm_reset(&dev->play_adpcm[0]);
    mma_play_adpcm_reset(&dev->play_adpcm[1]);

    return dev;
}

static void
sensation_speed_changed(void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    dev->visdac_timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) dev->visdac_freq));
}

void
sensation_close(void *priv)
{
    sensation_t *dev = (sensation_t *) priv;

    mma_rec_input(&dev->rec, 0); /* */

    sound_source_remove(dev->src_snd);
    sound_source_remove(dev->src_mma);
    sound_source_remove(dev->src_visdac);
    sound_line_monitor_remove(dev->line_mon);

    if (dev->log != NULL) {
        log_close(dev->log);
        dev->log = NULL;
    }

    free(dev);
}

static const device_config_t sensation_config[] = {
  // clang-format off
    {
        .name           = "receive_input",
        .description    = "Receive MIDI input",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t sensationaud_device = {
    .name          = "Tandy Sensation/VIS audio",
    .internal_name = "sensationaud",
    .flags         = DEVICE_ISA | DEVICE_AUDIO_IN, /* MMA recording */
    .local         = 0,
    .init          = sensation_init,
    .close         = sensation_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = sensation_speed_changed,
    .force_redraw  = NULL,
    .config        = sensation_config
};
