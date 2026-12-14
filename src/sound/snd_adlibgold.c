/*
 * Copyright 2026 Xeon3D.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/filters.h>
#include <86box/gameport.h>
#include <86box/io.h>
#include <86box/midi.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/pic.h>
#include <86box/sound.h>
#include <86box/snd_opl.h>
#include <86box/snd_ym7128.h>
#include <86box/snd_ymz263b.h>
#include <86box/plat_unused.h>

typedef struct adgold_t {
    int adgold_irq_status;
    int irq;
    int dma;

    uint8_t adgold_eeprom[0x1a];

    uint8_t adgold_status;
    int     adgold_38x_state;
    int     adgold_38x_addr;
    uint8_t adgold_38x_regs[0x1a];

    int     adgold_mma_addr;
    uint8_t adgold_mma_regs[2][0xe];

    int     adgold_mma_enable[2];
    uint8_t adgold_mma_fifo[2][256];
    int     adgold_mma_fifo_start[2];
    int     adgold_mma_fifo_end[2];
    uint8_t adgold_mma_status;

    int16_t adgold_mma_out[2];
    int     adgold_mma_intpos[2];

    pc_timer_t adgold_mma_timer_count;

    uint8_t adgold_midi_ctrl;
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
    } adgold_mma;

    fm_drv_t opl;
    ym7128_t ym7128;
    ym7128_t ym7128_mma; /* the surround processor of the sample stream */

    int fm_vol_l;
    int fm_vol_r;
    int samp_vol_l;
    int samp_vol_r;
    int aux_vol_l;
    int aux_vol_r;
    int vol_l;
    int vol_r;
    int treble;
    int bass;

    int16_t mma_buffer[2][SOUNDBUFLEN];

    int pos;

    const int *clock;
    void      *src_snd;

    const int *clock2;
    void      *src_mma;
    void      *line_mon; /* the mixer playing the line in */

    int gameport_enabled;

    int surround_enabled;

    int finish_dma;

    mma_play_adpcm_t play_adpcm[2];
    int              play_dma_channel;

    /* the MMA's recording side. */
    mma_rec_t rec;
    int       rec_on[2];
    int       rec_count[2];
    int       rec_dma_ch;   /* interleaved DMA: the channel whose unit goes next */
    int       rec_dma_byte; /* bytes of that unit already gone */
    int       rec_above[2];  /* the FIFO was above its level at the last check */
} adgold_t;

static void adgold_mma_follow_rate(adgold_t *adgold);

static int attenuation[0x40];
static int bass_attenuation[0x10] = {
    (int) (1.995 * 16384), /*12 dB - filter output is at +6 dB so we use 6 dB here*/
    (int) (1.995 * 16384),
    (int) (1.995 * 16384),
    (int) (1.413 * 16384), /*9 dB*/
    (int) (1 * 16384),     /*6 dB*/
    (int) (0.708 * 16384), /*3 dB*/
    (int) (0 * 16384),     /*0 dB*/
    (int) (0.708 * 16384), /*3 dB*/
    (int) (1 * 16384),     /*6 dB*/
    (int) (1.413 * 16384), /*9 dB*/
    (int) (1.995 * 16384), /*12 dB*/
    (int) (2.819 * 16384), /*15 dB*/
    (int) (2.819 * 16384),
    (int) (2.819 * 16384),
    (int) (2.819 * 16384),
    (int) (2.819 * 16384)
};

static int bass_cut[6] = {
    (int) (0.126 * 16384), /*-12 dB*/
    (int) (0.126 * 16384), /*-12 dB*/
    (int) (0.126 * 16384), /*-12 dB*/
    (int) (0.178 * 16384), /*-9 dB*/
    (int) (0.251 * 16384), /*-6 dB*/
    (int) (0.354 * 16384)  /*-3 dB - filter output is at +6 dB*/
};

static int treble_attenuation[0x10] = {
    (int) (1.995 * 16384), /*12 dB - filter output is at +6 dB so we use 6 dB here*/
    (int) (1.995 * 16384),
    (int) (1.995 * 16384),
    (int) (1.413 * 16384), /*9 dB*/
    (int) (1 * 16384),     /*6 dB*/
    (int) (0.708 * 16384), /*3 dB*/
    (int) (0 * 16384),     /*0 dB*/
    (int) (0.708 * 16384), /*3 dB*/
    (int) (1 * 16384),     /*6 dB*/
    (int) (1.413 * 16384), /*9 dB*/
    (int) (1.995 * 16384), /*12 dB*/
    (int) (1.995 * 16384),
    (int) (1.995 * 16384),
    (int) (1.995 * 16384),
    (int) (1.995 * 16384),
    (int) (1.995 * 16384)
};

static int treble_cut[6] = {
    (int) (0.126 * 16384), /*-12 dB*/
    (int) (0.126 * 16384), /*-12 dB*/
    (int) (0.126 * 16384), /*-12 dB*/
    (int) (0.178 * 16384), /*-9 dB*/
    (int) (0.251 * 16384), /*-6 dB*/
    (int) (0.354 * 16384)  /*-3 dB - filter output is at +6 dB*/
};

void adgold_timer_poll(void *priv);
void adgold_update(adgold_t *adgold);

void
adgold_update_irq_status(adgold_t *adgold)
{
    uint8_t temp = 0xf;

    if (!(adgold->adgold_mma_regs[0][8] & 0x10) && (adgold->adgold_mma_status & 0x10)) /*Timer 0*/
        temp &= ~2;
    if (!(adgold->adgold_mma_regs[0][8] & 0x20) && (adgold->adgold_mma_status & 0x20)) /*Timer 1*/
        temp &= ~2;
    if (!(adgold->adgold_mma_regs[0][8] & 0x40) && (adgold->adgold_mma_status & 0x40)) /*Timer 2*/
        temp &= ~2;
    if (!(adgold->adgold_mma_regs[0][0xd] & 0x01) && (adgold->adgold_mma_status & 0x04))
        temp &= ~2;
    if (!(adgold->adgold_mma_regs[0][0xd] & 0x04) && (adgold->adgold_mma_status & 0x08))
        temp &= ~2;
    if (!(adgold->adgold_mma_regs[0][0xd] & 0x10) && (adgold->adgold_mma_status & 0x80))
        temp &= ~2;
    if ((adgold->adgold_mma_status & 0x01) && !(adgold->adgold_mma_regs[0][0xc] & 2))
        temp &= ~2;
    if ((adgold->adgold_mma_status & 0x02) && !(adgold->adgold_mma_regs[1][0xc] & 2))
        temp &= ~2;

    adgold->adgold_status = temp;

    if ((adgold->adgold_status ^ 0xf) && !adgold->adgold_irq_status)
        picint(1 << adgold->irq);
    else if (!(adgold->adgold_status ^ 0xf) && adgold->adgold_irq_status)
        picintc(1 << adgold->irq);

    adgold->adgold_irq_status = adgold->adgold_status ^ 0xf;
}

static void
adgold_getsamp_dma(adgold_t *adgold, int channel, uint8_t reg9)
{
    int       dma_dat;
    const int bytes = mma_play_bytes(reg9, adgold->adgold_mma_regs[channel][0xc]);

    adgold->finish_dma = 0;

    /* room for a whole sample (8-bit too), and a DMA channel with
       nothing to give ends a fill loop as a full FIFO does. */
    if ((((adgold->adgold_mma_fifo_end[channel] - adgold->adgold_mma_fifo_start[channel]) & 255) + bytes) > 128) {
        adgold->finish_dma = 1;
        return;
    }

    dma_set_drq(adgold->dma, 1);
    dma_dat = dma_channel_read(adgold->dma);
    if (dma_dat == DMA_NODATA) {
        adgold->finish_dma = 1;
        return;
    }

    adgold->adgold_mma_fifo[channel][adgold->adgold_mma_fifo_end[channel]] = dma_dat;
    adgold->adgold_mma_fifo_end[channel] = (adgold->adgold_mma_fifo_end[channel] + 1) & 255;
    if (bytes == 2) {
        dma_dat = dma_channel_read(adgold->dma);
        if (dma_dat == DMA_NODATA)
            return;
        adgold->adgold_mma_fifo[channel][adgold->adgold_mma_fifo_end[channel]] = dma_dat;
        adgold->adgold_mma_fifo_end[channel]                                   = (adgold->adgold_mma_fifo_end[channel] + 1) & 255;
    }
    /* the FIFO flag is a latch that only a status read clears;
       dropped here, the IRQ could fall before the CPU takes it. */
    if (((adgold->adgold_mma_fifo_end[channel] - adgold->adgold_mma_fifo_start[channel]) & 255) >= adgold->adgold_mma_intpos[channel])
        dma_set_drq(adgold->dma, 0);
}

static int
adgold_mma_adpcm_interleaved(const adgold_t *adgold, uint8_t reg9)
{
    return (reg9 & MMA_R9_PLAY) && !(reg9 & MMA_R9_PCM) &&
           (adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV);
}

static void
adgold_mma_adpcm_dma(adgold_t *adgold, uint8_t reg9)
{
    if (!(adgold->adgold_mma_regs[0][0xc] & adgold->adgold_mma_regs[1][0xc] & MMA_RC_ENB))
        return;

    /* Keep the byte order across DMA block boundaries. */
    for (int i = 0; i < 256; i++) {
        adgold_getsamp_dma(adgold, adgold->play_dma_channel, reg9);
        if (adgold->finish_dma)
            break;
        adgold->play_dma_channel ^= 1;
    }
}

/* the MMA's recording (ADC). A channel records while GO is set with
   P/R clear (interleaved, channel 1 follows channel 0's P/R, FREQ and GO).
   Its samples go into the channel's FIFO in its data format; with ENB the
   DMA takes them out (alternating channels by sample when interleaved), or
   the CPU reads them from register 0Bh. The FIFO flag rises as more than
   the FIFO INT level come to wait; a full FIFO drops samples and sets OV. */
static int
adgold_mma_fifo_fill(const adgold_t *adgold, int ch)
{
    return (adgold->adgold_mma_fifo_end[ch] - adgold->adgold_mma_fifo_start[ch]) & 255;
}

static void
adgold_mma_rec_flags(adgold_t *adgold)
{
    for (int ch = 0; ch < 2; ch++) {
        int above;

        if (!adgold->rec_on[ch])
            continue;
        /* The flag rises as the FIFO passes the level, not again while it
           stays above: drivers read the status (clearing it) and leave the
           FIFO to the DMA, and a flag raised anew at every sample made an
           interrupt with nothing to say every sample period. */
        above = adgold_mma_fifo_fill(adgold, ch) > mma_rec_fifo_level(adgold->adgold_mma_regs[ch][0xc]);
        if (above && !adgold->rec_above[ch])
            adgold->adgold_mma_status |= (1 << ch);
        else if (!above)
            adgold->adgold_mma_status &= ~(1 << ch);
        adgold->rec_above[ch] = above;
    }
    adgold_update_irq_status(adgold);
}

static uint8_t
adgold_mma_fifo_read(adgold_t *adgold, int ch)
{
    uint8_t ret;

    /* Only a recording channel gives its FIFO to the CPU; a playing one
       reads back the register as before, so a stray read cannot take a
       byte of a 12-bit pair from the playback FIFO. */
    if (adgold->adgold_mma_regs[ch][9] & MMA_R9_PLAY)
        return adgold->adgold_mma_regs[ch][0xb];
    if (!adgold_mma_fifo_fill(adgold, ch))
        return 0x00;

    ret                                = adgold->adgold_mma_fifo[ch][adgold->adgold_mma_fifo_start[ch]];
    adgold->adgold_mma_fifo_start[ch] = (adgold->adgold_mma_fifo_start[ch] + 1) & 255;
    adgold_mma_rec_flags(adgold);

    return ret;
}

/* Whether channel ch records, and the host's input open while any does. */
static void
adgold_mma_rec_update(adgold_t *adgold)
{
    const uint8_t r9_0 = adgold->adgold_mma_regs[0][9];
    const int     ilv  = adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV;
    int           on[2];

    on[0] = ((r9_0 & (MMA_R9_RST | MMA_R9_PLAY | MMA_R9_GO)) == MMA_R9_GO);
    if (ilv)
        on[1] = on[0];
    else
        on[1] = ((adgold->adgold_mma_regs[1][9] & (MMA_R9_RST | MMA_R9_PLAY | MMA_R9_GO)) == MMA_R9_GO);

    for (int ch = 0; ch < 2; ch++) {
        if (on[ch] && !adgold->rec_on[ch]) {
            adgold->rec_count[ch] = mma_sample_period(adgold->adgold_mma_regs[ilv ? 0 : ch][9]);
            mma_rec_adpcm_reset(&adgold->rec, ch);
            adgold->rec_above[ch] = 0;
            adgold->rec_dma_ch   = 0;
            adgold->rec_dma_byte = 0;
        } else if (!on[ch] && adgold->rec_on[ch])
            adgold->adgold_mma_status &= ~(1 << ch);
        adgold->rec_on[ch] = on[ch];
    }

    mma_rec_input(&adgold->rec, on[0] || on[1]);
    if (!on[0] && !on[1])
        adgold_update_irq_status(adgold);
}

/* The ADC's input for a channel: the Aux input (the host's input) in stereo
   on channels 0/1, or mixed to mono on channel 0 with XMO (control register
   11h bit 2), through the channel's sampling gain (registers 2/3: value *
   10 / 256). The microphone and telephone inputs are not connected. */
static int
adgold_mma_rec_source(adgold_t *adgold, int ch)
{
    const int xmo  = adgold->adgold_38x_regs[0x11] & 0x04;
    const int gain = adgold->adgold_38x_regs[0x02 + ch];
    int       s;

    if (ch == 0)
        s = xmo ? ((adgold->rec.l + adgold->rec.r) / 2) : adgold->rec.l;
    else
        s = xmo ? 0 : adgold->rec.r;

    return (s * gain * 10) / 256;
}

static void
adgold_mma_rec_push(adgold_t *adgold, int ch, uint8_t reg9)
{
    uint8_t   bytes[2];
    const int n = mma_rec_encode(&adgold->rec, ch, adgold_mma_rec_source(adgold, ch), reg9,
                                 adgold->adgold_mma_regs[ch][0xc], bytes);

    for (int i = 0; i < n; i++) {
        if (adgold_mma_fifo_fill(adgold, ch) >= 128) {
            adgold->adgold_mma_status |= 0x80; /* overrun */
            break;
        }
        adgold->adgold_mma_fifo[ch][adgold->adgold_mma_fifo_end[ch]] = bytes[i];
        adgold->adgold_mma_fifo_end[ch]                              = (adgold->adgold_mma_fifo_end[ch] + 1) & 255;
    }
}

/* One byte from a channel's FIFO to the DMA; 0 when the DMA takes none. */
static int
adgold_mma_rec_dma_byte(adgold_t *adgold, int ch)
{
    if (!adgold_mma_fifo_fill(adgold, ch))
        return 0;
    if (dma_channel_write(adgold->dma, adgold->adgold_mma_fifo[ch][adgold->adgold_mma_fifo_start[ch]]) == DMA_NODATA)
        return 0;
    adgold->adgold_mma_fifo_start[ch] = (adgold->adgold_mma_fifo_start[ch] + 1) & 255;
    return 1;
}

static void
adgold_mma_rec_dma(adgold_t *adgold, int ch)
{
    const int ilv = (ch == 0) && (adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV);

    if (!(adgold->adgold_mma_regs[ch][0xc] & MMA_RC_ENB))
        return;

    dma_set_drq(adgold->dma, 1);
    if (ilv) {
        const int unit = mma_rec_unit(adgold->adgold_mma_regs[0][9], adgold->adgold_mma_regs[0][0xc]);

        for (;;) {
            const int c = adgold->rec_dma_ch;

            /* A unit only starts when both channels have one waiting. */
            if (!adgold->rec_dma_byte && ((adgold_mma_fifo_fill(adgold, c) < unit) || (adgold_mma_fifo_fill(adgold, c ^ 1) < unit)))
                break;
            if (!adgold_mma_rec_dma_byte(adgold, c))
                break;
            if (++adgold->rec_dma_byte >= unit) {
                adgold->rec_dma_byte = 0;
                adgold->rec_dma_ch ^= 1;
            }
        }
    } else
        while (adgold_mma_rec_dma_byte(adgold, ch))
            ;
    if (!adgold_mma_fifo_fill(adgold, ch))
        dma_set_drq(adgold->dma, 0);
}

static void
adgold_mma_rec_tick(adgold_t *adgold, int ch)
{
    const int     ilv  = (ch == 0) && (adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV);
    const uint8_t reg9 = adgold->adgold_mma_regs[ch][9];

    /* Both channels sample the same input frame; channel 0 moves it on, or
       channel 1 when it records alone. */
    if ((ch == 0) || !adgold->rec_on[0])
        mma_rec_next_frame(&adgold->rec, 1000000.0 / (mma_sample_period(reg9) * 1.88964));

    adgold_mma_rec_push(adgold, ch, reg9);
    if (ilv)
        adgold_mma_rec_push(adgold, 1, reg9);

    adgold_mma_rec_dma(adgold, ch);
    adgold_mma_rec_flags(adgold);
}

void
adgold_write(uint16_t addr, uint8_t val, void *priv)
{
    adgold_t *adgold = (adgold_t *) priv;
    switch (addr & 7) {
        case 0:
        case 1:
            adgold->opl.write(addr, val, adgold->opl.priv);
            break;

        case 2:
            if (val == 0xff) {
                adgold->adgold_38x_state = 1;
                return;
            }
            if (val == 0xfe) {
                adgold->adgold_38x_state = 0;
                return;
            }
            if (adgold->adgold_38x_state) /*Write to control chip*/
                adgold->adgold_38x_addr = val;
            else
                adgold->opl.write(addr, val, adgold->opl.priv);
            break;
        case 3:
            if (adgold->adgold_38x_state) {
                if (adgold->adgold_38x_addr >= 0x19)
                    break;
                switch (adgold->adgold_38x_addr) {
                    case 0x00: /*Control/ID*/
                        if (val & 1)
                            memcpy(adgold->adgold_38x_regs, adgold->adgold_eeprom, 0x1a);
                        if (val & 2)
                            memcpy(adgold->adgold_eeprom, adgold->adgold_38x_regs, 0x1a);
                        break;

                    case 0x04: /*Final output volume left*/
                        adgold->adgold_38x_regs[0x04] = val;
                        adgold->vol_l                 = attenuation[val & 0x3f];
                        break;
                    case 0x05: /*Final output volume right*/
                        adgold->adgold_38x_regs[0x05] = val;
                        adgold->vol_r                 = attenuation[val & 0x3f];
                        break;
                    case 0x06: /*Bass*/
                        adgold->adgold_38x_regs[0x06] = val;
                        adgold->bass                  = val & 0xf;
                        break;
                    case 0x07: /*Treble*/
                        adgold->adgold_38x_regs[0x07] = val;
                        adgold->treble                = val & 0xf;
                        break;

                    case 0x09: /*FM volume left*/
                        adgold->adgold_38x_regs[0x09] = val;
                        adgold->fm_vol_l              = (int) (int8_t) (val - 128);
                        break;
                    case 0x0a: /*FM volume right*/
                        adgold->adgold_38x_regs[0x0a] = val;
                        adgold->fm_vol_r              = (int) (int8_t) (val - 128);
                        break;
                    case 0x0b: /*Sample volume left*/
                        adgold->adgold_38x_regs[0x0b] = val;
                        adgold->samp_vol_l            = (int) (int8_t) (val - 128);
                        break;
                    case 0x0c: /*Sample volume right*/
                        adgold->adgold_38x_regs[0x0c] = val;
                        adgold->samp_vol_r            = (int) (int8_t) (val - 128);
                        break;
                    case 0x0d: /*Aux volume left*/
                        adgold->adgold_38x_regs[0x0d] = val;
                        adgold->aux_vol_l             = (int) (int8_t) (val - 128);
                        break;
                    case 0x0e: /*Aux volume right*/
                        adgold->adgold_38x_regs[0x0e] = val;
                        adgold->aux_vol_r             = (int) (int8_t) (val - 128);
                        break;

                    case 0x18: /*Surround*/
                        adgold->adgold_38x_regs[0x18] = val;
                        if (adgold->surround_enabled) {
                            ym7128_write(&adgold->ym7128, val);
                            ym7128_write(&adgold->ym7128_mma, val);
                        }
                        break;

                    default:
                        adgold->adgold_38x_regs[adgold->adgold_38x_addr] = val;
                        break;
                }
            } else
                adgold->opl.write(addr, val, adgold->opl.priv);
            break;
        case 4:
        case 6:
            adgold->adgold_mma_addr = val;
            break;
        case 5:
            if (adgold->adgold_mma_addr >= 0xf)
                break;
            switch (adgold->adgold_mma_addr) {
                case 0x2:
                    adgold->adgold_mma.timer0_latch = (adgold->adgold_mma.timer0_latch & 0xff00) | val;
                    break;
                case 0x3:
                    adgold->adgold_mma.timer0_latch = (adgold->adgold_mma.timer0_latch & 0xff) | (val << 8);
                    break;
                case 0x4:
                    adgold->adgold_mma.timerbase_latch = (adgold->adgold_mma.timerbase_latch & 0xf00) | val;
                    break;
                case 0x5:
                    adgold->adgold_mma.timerbase_latch = (adgold->adgold_mma.timerbase_latch & 0xff) | ((val & 0xf) << 8);
                    adgold->adgold_mma.timer1_latch    = val >> 4;
                    break;
                case 0x6:
                    adgold->adgold_mma.timer2_latch = (adgold->adgold_mma.timer2_latch & 0xff00) | val;
                    break;
                case 0x7:
                    adgold->adgold_mma.timer2_latch = (adgold->adgold_mma.timer2_latch & 0xff) | (val << 8);
                    break;

                case 0x8:
                    if ((val & 1) && !(adgold->adgold_mma_regs[0][8] & 1)) /*Reload timer 0*/
                        adgold->adgold_mma.timer0_count = adgold->adgold_mma.timer0_latch;

                    if ((val & 2) && !(adgold->adgold_mma_regs[0][8] & 2)) /*Reload timer 1*/
                        adgold->adgold_mma.timer1_count = adgold->adgold_mma.timer1_latch;

                    if ((val & 4) && !(adgold->adgold_mma_regs[0][8] & 4)) /*Reload timer 2*/
                        adgold->adgold_mma.timer2_count = adgold->adgold_mma.timer2_latch;

                    if ((val & 8) && !(adgold->adgold_mma_regs[0][8] & 8)) /*Reload base timer*/
                        adgold->adgold_mma.timerbase_count = adgold->adgold_mma.timerbase_latch;
                    break;

                case 0x9:
                    adgold->adgold_mma.voice_latch[0] = mma_sample_period(val);
                    if ((val & MMA_R9_RST) || ((val ^ adgold->adgold_mma_regs[0][9]) & (MMA_R9_PCM | MMA_R9_PLAY))) {
                        mma_play_adpcm_reset(&adgold->play_adpcm[0]);
                        adgold->play_dma_channel = 0;
                        if (adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV)
                            mma_play_adpcm_reset(&adgold->play_adpcm[1]);
                    }
                    if (val & MMA_R9_RST) {
                        adgold->adgold_mma_enable[0]   = 0;
                        adgold->adgold_mma_out[0]      = 0; /* no DC left behind */
                        adgold->adgold_mma_fifo_end[0] = adgold->adgold_mma_fifo_start[0] = 0;
                        adgold->adgold_mma_status &= ~0x01;
                        adgold_update_irq_status(adgold);
                        dma_set_drq(adgold->dma, 0);
                    }
                    if ((val & MMA_R9_GO) && (val & MMA_R9_PLAY)) {
                        if ((adgold->adgold_mma_regs[0][9] & (MMA_R9_GO | MMA_R9_PLAY)) != (MMA_R9_GO | MMA_R9_PLAY) ||
                            (val & MMA_R9_RST))
                            adgold->adgold_mma.voice_count[0] = adgold->adgold_mma.voice_latch[0];

                        if (adgold_mma_adpcm_interleaved(adgold, val)) {
                            adgold_mma_adpcm_dma(adgold, val);
                        } else if (adgold->adgold_mma_regs[0][0xc] & MMA_RC_ENB) {
                            if (adgold->adgold_mma_regs[0][0xc] & 0x80) {
                                adgold->adgold_mma_enable[1]      = 1;
                                adgold->adgold_mma.voice_count[1] = adgold->adgold_mma.voice_latch[1];

                                while (((adgold->adgold_mma_fifo_end[0] - adgold->adgold_mma_fifo_start[0]) & 255) < 128) {
                                    adgold_getsamp_dma(adgold, 0, val);
                                    adgold_getsamp_dma(adgold, 1, val);
                                    if (adgold->finish_dma)
                                        break;
                                }
                                if (((adgold->adgold_mma_fifo_end[0] - adgold->adgold_mma_fifo_start[0]) & 255) >= adgold->adgold_mma_intpos[0]) {
                                    adgold->adgold_mma_status &= ~0x01;
                                    adgold_update_irq_status(adgold);
                                    dma_set_drq(adgold->dma, 0);
                                }
                                if (((adgold->adgold_mma_fifo_end[1] - adgold->adgold_mma_fifo_start[1]) & 255) >= adgold->adgold_mma_intpos[1]) {
                                    adgold->adgold_mma_status &= ~0x02;
                                    adgold_update_irq_status(adgold);
                                    dma_set_drq(adgold->dma, 0);
                                }
                            } else {
                                while (((adgold->adgold_mma_fifo_end[0] - adgold->adgold_mma_fifo_start[0]) & 255) < 128) {
                                    adgold_getsamp_dma(adgold, 0, val);
                                    if (adgold->finish_dma)
                                        break;
                                }
                                if (((adgold->adgold_mma_fifo_end[0] - adgold->adgold_mma_fifo_start[0]) & 255) >= adgold->adgold_mma_intpos[0]) {
                                    adgold->adgold_mma_status &= ~0x01;
                                    adgold_update_irq_status(adgold);
                                    dma_set_drq(adgold->dma, 0);
                                }
                            }
                        }
                    }
                    adgold->adgold_mma_enable[0] = val & 0x01;
                    break;

                case 0xb:
                    if (((adgold->adgold_mma_fifo_end[0] - adgold->adgold_mma_fifo_start[0]) & 255) < 128) {
                        adgold->adgold_mma_fifo[0][adgold->adgold_mma_fifo_end[0]] = val;
                        adgold->adgold_mma_fifo_end[0]                             = (adgold->adgold_mma_fifo_end[0] + 1) & 255;
                        if (((adgold->adgold_mma_fifo_end[0] - adgold->adgold_mma_fifo_start[0]) & 255) >= adgold->adgold_mma_intpos[0]) {
                            adgold->adgold_mma_status &= ~0x01;
                            adgold_update_irq_status(adgold);
                            dma_set_drq(adgold->dma, 0);
                        }
                    }
                    break;

                case 0xc:
                    adgold->adgold_mma_intpos[0] = mma_rec_fifo_level(val); /* (7 - level) * 16, as the SDTK */
                    break;

                case 0xd:
                    adgold->adgold_midi_ctrl = val & 0x3f;

                    if ((adgold->adgold_midi_ctrl & 0x0f) != 0x0f) {
                        if ((adgold->adgold_midi_ctrl & 0x0f) == 0x00) {
                            adgold->uart_out  = 0;
                            adgold->uart_in   = 0;
                            adgold->midi_w    = 0;
                            adgold->midi_r    = 0;
                            adgold->midi_used = 0;
                            adgold->adgold_mma_status &= ~0x8c;
                        } else {
                            if (adgold->adgold_midi_ctrl & 0x01)
                                adgold->uart_in = 1;
                            if (adgold->adgold_midi_ctrl & 0x04)
                                adgold->uart_out = 1;
                            if (adgold->adgold_midi_ctrl & 0x02) {
                                adgold->uart_in   = 0;
                                adgold->midi_w    = 0;
                                adgold->midi_r    = 0;
                                adgold->midi_used = 0;
                            }
                            if (adgold->adgold_midi_ctrl & 0x08)
                                adgold->uart_out = 0;
                            adgold->adgold_mma_status &= ~0x80;
                        }
                    } else
                        adgold->adgold_mma_status &= ~0x8c;

                    if (!adgold->uart_out) {
                        midi_tx_reset(&adgold->midi_tx);
                        adgold->adgold_mma_status &= ~0x08;
                    }
                    adgold_update_irq_status(adgold);
                    break;

                case 0xe:
                    if (adgold->uart_out) {
                        midi_tx_write(&adgold->midi_tx, val);

                        adgold->adgold_mma_status &= ~0x08;
                        adgold_update_irq_status(adgold);
                    }
                    break;

                default:
                    break;
            }
            if (adgold->adgold_mma_addr < 0xe)
                adgold->adgold_mma_regs[0][adgold->adgold_mma_addr] = val;
            if ((adgold->adgold_mma_addr == 0x9) || (adgold->adgold_mma_addr == 0xc))
                adgold_mma_rec_update(adgold);
            adgold_mma_follow_rate(adgold);
            break;
        case 7:
            if (adgold->adgold_mma_addr >= 0xe)
                break;
            switch (adgold->adgold_mma_addr) {
                case 0x9:
                    adgold_update(adgold);
                    adgold->adgold_mma.voice_latch[1] = mma_sample_period(val);
                    if ((val & MMA_R9_RST) ||
                        (!(adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV) &&
                         ((val ^ adgold->adgold_mma_regs[1][9]) & (MMA_R9_PCM | MMA_R9_PLAY))))
                        mma_play_adpcm_reset(&adgold->play_adpcm[1]);
                    if (val & MMA_R9_RST) {
                        adgold->adgold_mma_enable[1]   = 0;
                        adgold->adgold_mma_out[1]      = 0; /* no DC left behind */
                        adgold->adgold_mma_fifo_end[1] = adgold->adgold_mma_fifo_start[1] = 0;
                        adgold->adgold_mma_status &= ~0x02;
                        adgold_update_irq_status(adgold);
                        dma_set_drq(adgold->dma, 0);
                    }
                    if ((val & MMA_R9_GO) && (val & MMA_R9_PLAY)) {
                        if ((adgold->adgold_mma_regs[1][9] & (MMA_R9_GO | MMA_R9_PLAY)) != (MMA_R9_GO | MMA_R9_PLAY) ||
                            (val & MMA_R9_RST))
                            adgold->adgold_mma.voice_count[1] = adgold->adgold_mma.voice_latch[1];

                        if ((adgold->adgold_mma_regs[1][0xc] & MMA_RC_ENB) &&
                            !adgold_mma_adpcm_interleaved(adgold, adgold->adgold_mma_regs[0][9])) {
                            while (((adgold->adgold_mma_fifo_end[1] - adgold->adgold_mma_fifo_start[1]) & 255) < 128) {
                                adgold_getsamp_dma(adgold, 1, val);
                                if (adgold->finish_dma)
                                    break;
                            }
                        }
                    }
                    adgold->adgold_mma_enable[1] = val & 0x01;
                    break;

                case 0xb:
                    if (((adgold->adgold_mma_fifo_end[1] - adgold->adgold_mma_fifo_start[1]) & 255) < 128) {
                        adgold->adgold_mma_fifo[1][adgold->adgold_mma_fifo_end[1]] = val;
                        adgold->adgold_mma_fifo_end[1]                             = (adgold->adgold_mma_fifo_end[1] + 1) & 255;
                        if (((adgold->adgold_mma_fifo_end[1] - adgold->adgold_mma_fifo_start[1]) & 255) >= adgold->adgold_mma_intpos[1]) {
                            adgold->adgold_mma_status &= ~0x02;
                            adgold_update_irq_status(adgold);
                            dma_set_drq(adgold->dma, 0);
                        }
                    }
                    break;

                case 0xc:
                    adgold->adgold_mma_intpos[1] = mma_rec_fifo_level(val); /* (7 - level) * 16, as the SDTK */
                    break;

                default:
                    break;
            }
            adgold->adgold_mma_regs[1][adgold->adgold_mma_addr] = val;
            if ((adgold->adgold_mma_addr == 0x9) || (adgold->adgold_mma_addr == 0xc))
                adgold_mma_rec_update(adgold);
            adgold_mma_follow_rate(adgold);
            break;

        default:
            break;
    }
}

uint8_t
adgold_read(uint16_t addr, void *priv)
{
    adgold_t *adgold = (adgold_t *) priv;
    uint8_t   temp   = 0;

    switch (addr & 7) {
        case 0:
        case 1:
            temp = adgold->opl.read(addr, adgold->opl.priv);
            break;

        case 2:
            if (adgold->adgold_38x_state) /*Read from control chip*/
                temp = adgold->adgold_status;
            else
                temp = adgold->opl.read(addr, adgold->opl.priv);
            break;

        case 3:
            if (adgold->adgold_38x_state) {
                if (adgold->adgold_38x_addr >= 0x19) {
                    temp = 0xff;
                    break;
                }
                switch (adgold->adgold_38x_addr) {
                    case 0x00: /*Control/ID*/
                        if (adgold->surround_enabled)
                            temp = 0x51; /*8-bit ISA, surround module, no telephone/CD-ROM*/
                        else
                            temp = 0x71; /*8-bit ISA, no telephone/surround/CD-ROM*/
                        break;

                    default:
                        temp = adgold->adgold_38x_regs[adgold->adgold_38x_addr];
                        break;
                }
            } else
                temp = adgold->opl.read(addr, adgold->opl.priv);
            break;

        case 4:
        case 6:
            temp = adgold->adgold_mma_status;
            adgold->adgold_mma_status &= ~0xf3; /*JUKEGOLD expects timer status flags to auto-clear*/
            adgold_update_irq_status(adgold);
            break;
        case 5:
            if (adgold->adgold_mma_addr >= 0xf) {
                temp = 0xff;
                break;
            }
            switch (adgold->adgold_mma_addr) {
                case 6: /*Timer 2 low*/
                    adgold->adgold_mma.timer2_read = adgold->adgold_mma.timer2_count;
                    adgold->adgold_mma_status |= 0x40;
                    temp = adgold->adgold_mma.timer2_read & 0xff;
                    break;
                case 7: /*Timer 2 high*/
                    temp = adgold->adgold_mma.timer2_read >> 8;
                    break;

                case 0xb: /* PCM data (the record FIFO) */
                    temp = adgold_mma_fifo_read(adgold, 0);
                    break;

                case 0xe:
                    temp = 0;
                    if (adgold->uart_in) {
                        temp = adgold->midi_queue[adgold->midi_r];
                        if (adgold->midi_r != adgold->midi_w) {
                            adgold->midi_r++;
                            adgold->midi_r &= 0x0f;
                            if (adgold->midi_used > 0)
                                adgold->midi_used--;
                        }
                        adgold->adgold_mma_status &= ~0x04;
                        adgold_update_irq_status(adgold);
                    }
                    break;

                default:
                    temp = adgold->adgold_mma_regs[0][adgold->adgold_mma_addr];
                    break;
            }
            break;
        case 7:
            if (adgold->adgold_mma_addr >= 0xe)
                temp = 0xff;
            else if (adgold->adgold_mma_addr == 0xb) /* PCM data (the record FIFO) */
                temp = adgold_mma_fifo_read(adgold, 1);
            else
                temp = adgold->adgold_mma_regs[1][adgold->adgold_mma_addr];
            break;

        default:
            break;
    }
    return temp;
}

void
adgold_update(adgold_t *adgold)
{
    const int clk = SOUND_CLOCK(adgold->clock2, sound_pos_global);

    for (; adgold->pos < clk; adgold->pos++) {
        adgold->mma_buffer[0][adgold->pos] = adgold->mma_buffer[1][adgold->pos] = 0;

        if (adgold->adgold_mma_regs[0][9] & 0x20)
            adgold->mma_buffer[0][adgold->pos] += adgold->adgold_mma_out[0] / 2;
        if (adgold->adgold_mma_regs[0][9] & 0x40)
            adgold->mma_buffer[1][adgold->pos] += adgold->adgold_mma_out[0] / 2;

        if (adgold->adgold_mma_regs[1][9] & 0x20)
            adgold->mma_buffer[0][adgold->pos] += adgold->adgold_mma_out[1] / 2;
        if (adgold->adgold_mma_regs[1][9] & 0x40)
            adgold->mma_buffer[1][adgold->pos] += adgold->adgold_mma_out[1] / 2;
    }
}

static void
adgold_mma_play_sample(adgold_t *adgold, int channel, uint8_t reg9)
{
    const uint8_t regc  = adgold->adgold_mma_regs[channel][0xc];
    const int     start = adgold->adgold_mma_fifo_start[channel];
    int           bytes = mma_play_bytes(reg9, regc);

    /* Hold the last sample while waiting for more FIFO data. */
    if (adgold_mma_fifo_fill(adgold, channel) < bytes)
        return;

    const uint8_t b0 = adgold->adgold_mma_fifo[channel][start];

    if (reg9 & MMA_R9_PCM) {
        const uint8_t b1 = adgold->adgold_mma_fifo[channel][(start + 1) & 255];

        adgold->adgold_mma_out[channel] = mma_play_decode(regc, adgold->rec.offset8, b0, b1);
    } else {
        bytes = mma_play_adpcm_decode(&adgold->play_adpcm[channel], b0, &adgold->adgold_mma_out[channel]);
    }

    adgold->adgold_mma_fifo_start[channel] = (start + bytes) & 255;
}

static void
adgold_mma_poll(adgold_t *adgold, int channel, int interleaved)
{
    const uint8_t reg9_ch0 = adgold->adgold_mma_regs[0][9];
    const int     control  = ((adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV) &&
                              ((reg9_ch0 & (MMA_R9_GO | MMA_R9_PLAY)) == (MMA_R9_GO | MMA_R9_PLAY))) ? 0 : channel;
    const uint8_t reg9     = adgold->adgold_mma_regs[control][9];
    const uint8_t regc     = adgold->adgold_mma_regs[channel][0xc];

    adgold_update(adgold);

    if (interleaved) {
        /* A short DMA block can leave only one channel with a new byte. */
        if (adgold_mma_fifo_fill(adgold, 0) && adgold_mma_fifo_fill(adgold, 1)) {
            adgold_mma_play_sample(adgold, 0, reg9);
            adgold_mma_play_sample(adgold, 1, reg9);
        }
        adgold_mma_adpcm_dma(adgold, reg9);
    } else {
        adgold_mma_play_sample(adgold, channel, reg9);
        if (regc & MMA_RC_ENB) {
            for (int i = 0; i < 128; i++) {
                adgold_getsamp_dma(adgold, channel, reg9);
                if (adgold->finish_dma)
                    break;
            }
        }
    }

    for (int ch = channel; ch <= (interleaved ? 1 : channel); ch++) {
        if ((adgold_mma_fifo_fill(adgold, ch) < adgold->adgold_mma_intpos[ch]) && !(adgold->adgold_mma_status & (1 << ch))) {
            adgold->adgold_mma_status |= (1 << ch);
            adgold_update_irq_status(adgold);
        }
    }
}

/* The sample stream follows the sample rate of the channel the guest is playing or recording. */
static void
adgold_mma_follow_rate(adgold_t *adgold)
{
    int ch = 0;

    if (!adgold->adgold_mma_enable[0] && !adgold->rec_on[0] && (adgold->adgold_mma_enable[1] || adgold->rec_on[1]))
        ch = 1;

    const int period = mma_sample_period(adgold->adgold_mma_regs[ch][9]);

    if (period > 0)
        sound_source_set_rate(adgold->src_mma, 1000000.0 / (period * 1.88964));
}

void
adgold_timer_poll(void *priv)
{
    adgold_t *adgold = (adgold_t *) priv;

    /*A small timer period will result in hangs.*/
    timer_advance_u64(&adgold->adgold_mma_timer_count, (uint64_t) ((double) TIMER_USEC * 1.88964));

    if (adgold->adgold_midi_ctrl & 0x3f) {
        if ((adgold->adgold_midi_ctrl & 0x3f) != 0x3f) {
            if (adgold->uart_out && midi_tx_ready(&adgold->midi_tx))
                adgold->adgold_mma_status |= 0x08;
            if (adgold->adgold_midi_ctrl & 0x10)
                adgold->adgold_mma_status |= 0x80;
        }
        adgold_update_irq_status(adgold);
    }

    if (adgold->adgold_mma_regs[0][8] & 0x01) /*Timer 0*/
    {
        adgold->adgold_mma.timer0_count--;
        if (!adgold->adgold_mma.timer0_count) {
            adgold->adgold_mma.timer0_count = adgold->adgold_mma.timer0_latch;
            adgold->adgold_mma_status |= 0x10;
            adgold_update_irq_status(adgold);
        }
    }
    if (adgold->adgold_mma_regs[0][8] & 0x08) /*Base timer*/
    {
        adgold->adgold_mma.timerbase_count--;
        if (!adgold->adgold_mma.timerbase_count) {
            adgold->adgold_mma.timerbase_count = adgold->adgold_mma.timerbase_latch;
            if (adgold->adgold_mma_regs[0][8] & 0x02) /*Timer 1*/
            {
                adgold->adgold_mma.timer1_count--;
                if (!adgold->adgold_mma.timer1_count) {
                    adgold->adgold_mma.timer1_count = adgold->adgold_mma.timer1_latch;
                    adgold->adgold_mma_status |= 0x20;
                    adgold_update_irq_status(adgold);
                }
            }
            if (adgold->adgold_mma_regs[0][8] & 0x04) /*Timer 2*/
            {
                adgold->adgold_mma.timer2_count--;
                if (!adgold->adgold_mma.timer2_count) {
                    adgold->adgold_mma.timer2_count = adgold->adgold_mma.timer2_latch;
                    adgold->adgold_mma_status |= 0x40;
                    adgold_update_irq_status(adgold);
                }
            }
        }
    }

    /* a recording channel samples instead (an interleaved pair on
       channel 0's clock). */
    const int adpcm_interleaved = adgold_mma_adpcm_interleaved(adgold, adgold->adgold_mma_regs[0][9]);

    if (adgold->rec_on[0]) {
        if (--adgold->rec_count[0] <= 0) {
            adgold->rec_count[0] = mma_sample_period(adgold->adgold_mma_regs[0][9]);
            adgold_mma_rec_tick(adgold, 0);
        }
    } else if (adgold->adgold_mma_enable[0]) {
        adgold->adgold_mma.voice_count[0]--;
        if (!adgold->adgold_mma.voice_count[0]) {
            adgold->adgold_mma.voice_count[0] = adgold->adgold_mma.voice_latch[0];
            adgold_mma_poll(adgold, 0, adpcm_interleaved);
        }
    }
    if (adgold->rec_on[1]) {
        if (!(adgold->rec_on[0] && (adgold->adgold_mma_regs[0][0xc] & MMA_RC_ILV)) && (--adgold->rec_count[1] <= 0)) {
            adgold->rec_count[1] = mma_sample_period(adgold->adgold_mma_regs[1][9]);
            adgold_mma_rec_tick(adgold, 1);
        }
    } else if (!adpcm_interleaved && adgold->adgold_mma_enable[1]) {
        adgold->adgold_mma.voice_count[1]--;
        if (!adgold->adgold_mma.voice_count[1]) {
            adgold->adgold_mma.voice_count[1] = adgold->adgold_mma.voice_latch[1];
            adgold_mma_poll(adgold, 1, 0);
        }
    }
}

static void
adgold_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    adgold_t *adgold        = (adgold_t *) priv;
    int16_t  *adgold_buffer = calloc(len * 2, sizeof(int16_t));
    if (adgold_buffer == NULL)
        fatal("adgold_buffer = NULL");

    int32_t *opl_buf = adgold->opl.update(adgold->opl.priv);

    for (int c = 0; c < len * 2; c += 2) {
        adgold_buffer[c] = ((opl_buf[c] * adgold->fm_vol_l) >> 7) / 2;
        adgold_buffer[c + 1] = ((opl_buf[c + 1] * adgold->fm_vol_r) >> 7) / 2;
    }

    if (adgold->surround_enabled)
        ym7128_apply(&adgold->ym7128, adgold_buffer, len);

    switch (adgold->adgold_38x_regs[0x8] & 6) {
        case 0:
            for (int c = 0; c < len * 2; c++)
                adgold_buffer[c] = 0;
            break;
        case 2: /*Left channel only*/
            for (int c = 0; c < len * 2; c += 2)
                adgold_buffer[c + 1] = adgold_buffer[c];
            break;
        case 4: /*Right channel only*/
            for (int c = 0; c < len * 2; c += 2)
                adgold_buffer[c] = adgold_buffer[c + 1];
            break;
        case 6: /*Left and right channels*/
            break;

        default:
            break;
    }

    switch (adgold->adgold_38x_regs[0x8] & 0x18) {
        case 0x00: /*Forced mono*/
            for (int c = 0; c < len * 2; c += 2)
                adgold_buffer[c] = adgold_buffer[c + 1] = ((int32_t) adgold_buffer[c] + (int32_t) adgold_buffer[c + 1]) / 2;
            break;
        case 0x08: /*Linear stereo*/
            break;
        case 0x10: /*Pseudo stereo*/
            /*Filter left channel, leave right channel unchanged*/
            /*Filter cutoff is largely a guess*/
            for (int c = 0; c < len * 2; c += 2)
                adgold_buffer[c] += adgold_pseudo_stereo_iir(0, adgold_buffer[c]);
            break;
        case 0x18: /*Spatial stereo*/
            /*Quite probably wrong, I only have the diagram in the TDA8425 datasheet
              and a very vague understanding of how op-amps work to go on*/
            for (int c = 0; c < len * 2; c += 2) {
                int16_t l = adgold_buffer[c];
                int16_t r = adgold_buffer[c + 1];

                adgold_buffer[c] += (r / 3) + ((l * 2) / 3);
                adgold_buffer[c + 1] += (l / 3) + ((r * 2) / 3);
            }
            break;

        default:
            break;
    }

    for (int c = 0; c < len * 2; c += 2) {
        int32_t temp;
        int32_t lowpass;
        int32_t highpass;

        /*Output is deliberately halved to avoid clipping*/
        temp     = ((int32_t) adgold_buffer[c] * adgold->vol_l) >> 17;
        lowpass  = adgold_lowpass_iir(0, temp);
        highpass = adgold_highpass_iir(0, temp);
        if (adgold->bass > 6)
            temp += (lowpass * bass_attenuation[adgold->bass]) >> 14;
        else if (adgold->bass < 6)
            temp = highpass + ((temp * bass_cut[adgold->bass]) >> 14);
        if (adgold->treble > 6)
            temp += (highpass * treble_attenuation[adgold->treble]) >> 14;
        else if (adgold->treble < 6)
            temp = lowpass + ((temp * treble_cut[adgold->treble]) >> 14);
        if (temp < -32768)
            temp = -32768;
        if (temp > 32767)
            temp = 32767;
        buffer[c] += temp;

        temp     = ((int32_t) adgold_buffer[c + 1] * adgold->vol_r) >> 17;
        lowpass  = adgold_lowpass_iir(1, temp);
        highpass = adgold_highpass_iir(1, temp);
        if (adgold->bass > 6)
            temp += (lowpass * bass_attenuation[adgold->bass]) >> 14;
        else if (adgold->bass < 6)
            temp = highpass + ((temp * bass_cut[adgold->bass]) >> 14);
        if (adgold->treble > 6)
            temp += (highpass * treble_attenuation[adgold->treble]) >> 14;
        else if (adgold->treble < 6)
            temp = lowpass + ((temp * treble_cut[adgold->treble]) >> 14);
        if (temp < -32768)
            temp = -32768;
        if (temp > 32767)
            temp = 32767;
        buffer[c + 1] += temp;
    }

    adgold->opl.reset_buffer(adgold->opl.priv);

    free(adgold_buffer);
}

static void
adgold_get_mma_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    adgold_t *adgold     = (adgold_t *) priv;
    int16_t  *mma_buffer = calloc(len * 2, sizeof(int16_t));
    if (mma_buffer == NULL)
        fatal("mma_buffer = NULL");

    adgold_update(adgold);

    for (int c = 0; c < len * 2; c += 2) {
        mma_buffer[c] = ((adgold->mma_buffer[0][c >> 1] * adgold->samp_vol_l) >> 7) / 4;
        mma_buffer[c + 1] = ((adgold->mma_buffer[1][c >> 1] * adgold->samp_vol_r) >> 7) / 4;
    }

    if (adgold->surround_enabled)
        ym7128_apply(&adgold->ym7128_mma, mma_buffer, len);

    switch (adgold->adgold_38x_regs[0x8] & 6) {
        case 0:
            for (int c = 0; c < len * 2; c++)
                mma_buffer[c] = 0;
            break;
        case 2: /*Left channel only*/
            for (int c = 0; c < len * 2; c += 2)
                mma_buffer[c + 1] = mma_buffer[c];
            break;
        case 4: /*Right channel only*/
            for (int c = 0; c < len * 2; c += 2)
                mma_buffer[c] = mma_buffer[c + 1];
            break;
        case 6: /*Left and right channels*/
            break;

        default:
            break;
    }

    switch (adgold->adgold_38x_regs[0x8] & 0x18) {
        case 0x00: /*Forced mono*/
            for (int c = 0; c < len * 2; c += 2)
                mma_buffer[c] = mma_buffer[c + 1] = ((int32_t) mma_buffer[c] + (int32_t) mma_buffer[c + 1]) / 2;
            break;
        case 0x08: /*Linear stereo*/
            break;
        case 0x10: /*Pseudo stereo*/
            /*Filter left channel, leave right channel unchanged*/
            /*Filter cutoff is largely a guess*/
            for (int c = 0; c < len * 2; c += 2)
                mma_buffer[c] += adgold_pseudo_stereo_iir(1, mma_buffer[c]);
            break;
        case 0x18: /*Spatial stereo*/
            /*Quite probably wrong, I only have the diagram in the TDA8425 datasheet
              and a very vague understanding of how op-amps work to go on*/
            for (int c = 0; c < len * 2; c += 2) {
                int16_t l = mma_buffer[c];
                int16_t r = mma_buffer[c + 1];

                mma_buffer[c] += (r / 3) + ((l * 2) / 3);
                mma_buffer[c + 1] += (l / 3) + ((r * 2) / 3);
            }
            break;

        default:
            break;
    }

    for (int c = 0; c < len * 2; c += 2) {
        int32_t temp;
        int32_t lowpass;
        int32_t highpass;

        /*Output is deliberately halved to avoid clipping*/
        temp     = ((int32_t) mma_buffer[c] * adgold->vol_l) >> 17;
        lowpass  = adgold_lowpass_iir(2, temp);
        highpass = adgold_highpass_iir(2, temp);
        if (adgold->bass > 6)
            temp += (lowpass * bass_attenuation[adgold->bass]) >> 14;
        else if (adgold->bass < 6)
            temp = highpass + ((temp * bass_cut[adgold->bass]) >> 14);
        if (adgold->treble > 6)
            temp += (highpass * treble_attenuation[adgold->treble]) >> 14;
        else if (adgold->treble < 6)
            temp = lowpass + ((temp * treble_cut[adgold->treble]) >> 14);
        if (temp < -32768)
            temp = -32768;
        if (temp > 32767)
            temp = 32767;
        buffer[c] += temp;

        temp     = ((int32_t) mma_buffer[c + 1] * adgold->vol_r) >> 17;
        lowpass  = adgold_lowpass_iir(3, temp);
        highpass = adgold_highpass_iir(3, temp);
        if (adgold->bass > 6)
            temp += (lowpass * bass_attenuation[adgold->bass]) >> 14;
        else if (adgold->bass < 6)
            temp = highpass + ((temp * bass_cut[adgold->bass]) >> 14);
        if (adgold->treble > 6)
            temp += (highpass * treble_attenuation[adgold->treble]) >> 14;
        else if (adgold->treble < 6)
            temp = lowpass + ((temp * treble_cut[adgold->treble]) >> 14);
        if (temp < -32768)
            temp = -32768;
        if (temp > 32767)
            temp = 32767;
        buffer[c + 1] += temp;
    }

    adgold->pos = 0;

    free(mma_buffer);
}

static void
adgold_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const adgold_t *adgold = (adgold_t *) priv;
    double          c;
    int             aux = channel ? adgold->aux_vol_r : adgold->aux_vol_l;
    int             vol = channel ? adgold->vol_r : adgold->vol_l;

    c       = ((((*buffer) * aux) / 4096.0) * vol) / 4096.0;
    *buffer = c;
}

/* Line In into the output mix: the line jack feeds the control chip's
   stereo Aux input, as the CD connector does, so it goes through the Aux
   volume (0Dh/0Eh) and the final output volume (04h/05h). */
static void
adgold_line_gain(void *priv, double *l, double *r)
{
    const adgold_t *adgold = (const adgold_t *) priv;

    *l = (((double) adgold->aux_vol_l / 4096.0) * adgold->vol_l) / 4096.0;
    *r = (((double) adgold->aux_vol_r / 4096.0) * adgold->vol_r) / 4096.0;
}

static void
adgold_input_msg(void *priv, uint8_t *msg, uint32_t len)
{
    adgold_t *adgold = (adgold_t *) priv;

    if (adgold->sysex)
        return;

    if (adgold->uart_in) {
        adgold->adgold_mma_status |= 0x04;

        for (uint32_t i = 0; i < len; i++) {
            adgold->midi_queue[adgold->midi_w++] = msg[i];
            adgold->midi_w &= 0x0f;
            adgold->midi_used++;
        }

        adgold_update_irq_status(adgold);
    }
}

static int
adgold_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int abort)
{
    adgold_t *adgold = (adgold_t *) priv;

    if (abort) {
        adgold->sysex = 0;
        return 0;
    }
    adgold->sysex = 1;
    for (uint32_t i = 0; i < len; i++) {
        if (adgold->midi_used >= 15)
            return (len - i);
        adgold->midi_queue[adgold->midi_w++] = buffer[i];
        adgold->midi_w &= 0x0f;
        adgold->midi_used++;
    }
    adgold->sysex = 0;
    return 0;
}

static int
adgold_input_remain(void *priv)
{
    adgold_t *adgold = (adgold_t *) priv;

    return (16 - adgold->midi_used);
}

void *
adgold_init(UNUSED(const device_t *info))
{
    FILE     *fp;
    int       c;
    double    out;
    adgold_t *adgold = calloc(1, sizeof(adgold_t));

    adgold->dma              = device_get_config_int("dma");
    adgold->irq              = device_get_config_int("irq");
    adgold->surround_enabled = device_get_config_int("surround");
    adgold->gameport_enabled = device_get_config_int("gameport");

    fm_driver_get_ex(FM_YMF262, &adgold->opl, 3);
    if (adgold->surround_enabled) {
        ym7128_init(&adgold->ym7128);
        ym7128_init(&adgold->ym7128_mma);
    }

    out = 65536.0; /*Main volume control ranges from +6 dB to -64 dB in 2 dB steps, then remaining settings are -80 dB (effectively 0)*/
    for (c = 0x3f; c >= 0x1c; c--) {
        attenuation[c] = (int) out;
        out /= 1.25963; /*2 dB steps*/
    }
    for (; c >= 0; c--)
        attenuation[c] = 0;

    adgold->adgold_eeprom[0x00] = 0x00;
    adgold->adgold_eeprom[0x01] = 0x00;
    adgold->adgold_eeprom[0x02] = 0x7f;
    adgold->adgold_eeprom[0x03] = 0x7f;
    adgold->adgold_eeprom[0x04] = 0xf8; /* vol_l */
    adgold->adgold_eeprom[0x05] = 0xf8; /* vol_r */
    adgold->adgold_eeprom[0x06] = 0xf6; /* bass */
    adgold->adgold_eeprom[0x07] = 0xf6; /* treble */
    adgold->adgold_eeprom[0x08] = 0xce;
    adgold->adgold_eeprom[0x09] = 0xff; /* fm_vol_l */
    adgold->adgold_eeprom[0x0a] = 0xff; /* fm_vol_r */
    adgold->adgold_eeprom[0x0b] = 0xff; /* samp_vol_l */
    adgold->adgold_eeprom[0x0c] = 0xff; /* samp_vol_r */
    adgold->adgold_eeprom[0x0d] = 0xff; /* aux_vol_l */
    adgold->adgold_eeprom[0x0e] = 0xff; /* aux_vol_r */
    adgold->adgold_eeprom[0x0f] = 0xff;
    adgold->adgold_eeprom[0x10] = 0xff;
    adgold->adgold_eeprom[0x11] = 0x20;
    adgold->adgold_eeprom[0x12] = 0x00;
    adgold->adgold_eeprom[0x13] = 0x00;
    adgold->adgold_eeprom[0x14] = 0x00;
    adgold->adgold_eeprom[0x15] = 0x388 / 8; /*Present at 388-38f*/
    adgold->adgold_eeprom[0x16] = 0x00;
    adgold->adgold_eeprom[0x17] = 0x68;
    adgold->adgold_eeprom[0x18] = 0x00; /* Surround */
    adgold->adgold_eeprom[0x19] = 0x00;

    fp = nvr_fopen("adgold.bin", "rb");
    if (fp) {
        if (fread(adgold->adgold_eeprom, 1, 0x1a, fp) != 0x1a)
            fatal("adgold_init(): Error reading data\n");
        fclose(fp);
    }

    adgold->adgold_status   = 0xf;
    adgold->adgold_38x_addr = 0;
    /* registers 13h/14h as the SDTK reads them (CONTROL.C): 13h is
       DEN0 (7), DMA SEL 0 (6:4), AEN (3), INT SEL (2:0); 14h is DEN1 (7),
       DMA SEL 1 (6:4). They follow the configured IRQ and DMA, whatever the
       saved EEPROM says (it used to get the DMA in bits 4:3 and no enables,
       so the SDTK's wave driver found no DMA channel to record or play with). */
    adgold->adgold_eeprom[0x13] = 0x80 | (adgold->dma << 4) | 0x08;
    switch (adgold->irq) {
        case 3:
            adgold->adgold_eeprom[0x13] |= 0x00;
            break;
        case 4:
            adgold->adgold_eeprom[0x13] |= 0x01;
            break;
        case 5:
            adgold->adgold_eeprom[0x13] |= 0x02;
            break;
        case 7:
            adgold->adgold_eeprom[0x13] |= 0x03;
            break;

        default:
            break;
    }
    adgold->adgold_eeprom[0x14] = 0x80 | (adgold->dma << 4);
    memcpy(adgold->adgold_38x_regs, adgold->adgold_eeprom, 0x19);
    adgold->vol_l      = attenuation[adgold->adgold_eeprom[0x04] & 0x3f];
    adgold->vol_r      = attenuation[adgold->adgold_eeprom[0x05] & 0x3f];
    adgold->bass       = adgold->adgold_eeprom[0x06] & 0xf;
    adgold->treble     = adgold->adgold_eeprom[0x07] & 0xf;
    adgold->fm_vol_l   = (int) (int8_t) (adgold->adgold_eeprom[0x09] - 128);
    adgold->fm_vol_r   = (int) (int8_t) (adgold->adgold_eeprom[0x0a] - 128);
    adgold->samp_vol_l = (int) (int8_t) (adgold->adgold_eeprom[0x0b] - 128);
    adgold->samp_vol_r = (int) (int8_t) (adgold->adgold_eeprom[0x0c] - 128);
    adgold->aux_vol_l  = (int) (int8_t) (adgold->adgold_eeprom[0x0d] - 128);
    adgold->aux_vol_r  = (int) (int8_t) (adgold->adgold_eeprom[0x0e] - 128);

    adgold->adgold_mma_enable[0]     = 0;
    adgold->adgold_mma_fifo_start[0] = adgold->adgold_mma_fifo_end[0] = 0;

    /*388/389 are handled by adlib_init*/
    io_sethandler(0x0388, 0x0008, adgold_read, NULL, NULL, adgold_write, NULL, NULL, adgold);

    if (adgold->gameport_enabled)
        gameport_remap(gameport_add(&gameport_201_device), 0x201);

    midi_tx_init(&adgold->midi_tx, NULL, 1, NULL, NULL);
    timer_add(&adgold->adgold_mma_timer_count, adgold_timer_poll, adgold, 1);

    adgold->src_snd = sound_source_add_stream(I_NORMAL, adgold_get_buffer, adgold);
    adgold->src_mma = sound_source_add_stream(I_NORMAL, adgold_get_mma_buffer, adgold);
    sound_source_set_label(adgold->src_snd, "FM");
    sound_source_set_label(adgold->src_mma, "PCM");
    sound_source_set_rate(adgold->src_mma, 1000000.0 / (mma_sample_period(adgold->adgold_mma_regs[0][9]) * 1.88964));
    adgold->clock   = sound_source_get_pos_ptr(adgold->src_snd);
    adgold->clock2  = sound_source_get_pos_ptr(adgold->src_mma);
    if (adgold->opl.set_clock != NULL)
        adgold->opl.set_clock(adgold->opl.priv, adgold->clock);
    sound_in_add_handler(mma_rec_put_buffer, &adgold->rec); /* */

    sound_set_cd_audio_filter(adgold_filter_cd_audio, adgold);
    adgold->line_mon = sound_line_monitor_add(adgold_line_gain, adgold);

    if (device_get_config_int("receive_input"))
        midi_in_handler(1, adgold_input_msg, adgold_input_sysex, adgold_input_remain, adgold);

    mma_play_adpcm_reset(&adgold->play_adpcm[0]);
    mma_play_adpcm_reset(&adgold->play_adpcm[1]);

    return adgold;
}

void
adgold_close(void *priv)
{
    FILE     *fp;
    adgold_t *adgold = (adgold_t *) priv;

    mma_rec_input(&adgold->rec, 0); /* */
    sound_source_remove(adgold->src_snd);
    sound_source_remove(adgold->src_mma);
    sound_line_monitor_remove(adgold->line_mon);

    fp = nvr_fopen("adgold.bin", "wb");
    if (fp) {
        fwrite(adgold->adgold_eeprom, 0x1a, 1, fp);
        fclose(fp);
    }

    free(adgold);
}

static const device_config_t adgold_config[] = {
  // clang-format off
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 7,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 3", .value = 3 },
            { .description = "IRQ 4", .value = 4 },
            { .description = "IRQ 5", .value = 5 },
            { .description = "IRQ 7", .value = 7 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "dma",
        .description    = "Low DMA",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "DMA 1", .value = 1 },
            { .description = "DMA 3", .value = 3 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gameport",
        .description    = "Enable Game port",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "surround",
        .description    = "Surround module",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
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

const device_t adgold_device = {
    .name          = "AdLib Gold",
    .internal_name = "adlibgold",
    .flags         = DEVICE_ISA | DEVICE_AUDIO_IN, /* MMA recording */
    .local         = 0,
    .init          = adgold_init,
    .close         = adgold_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = adgold_config
};
