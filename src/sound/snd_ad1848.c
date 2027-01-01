/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          AD1848 / CS4248 / CS4231 (Windows Sound System) codec emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          TheCollector1995, <mariogplayer@gmail.com>
 *          RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2018-2020 TheCollector1995.
 *          Copyright 2021-2025 RichardG.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/dma.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include <86box/snd_ad1848.h>
#include <86box/plat_fallthrough.h>
#include <86box/filters.h>

#define CS4231 0x80
#define CS4232 0x02
#define CS4236 0x03

#define AD1848_REC_SAFEFTY_MARGIN 4096
#define AD1848_REC_MAX_MARGIN (AD1848_REC_SAFEFTY_MARGIN * 2)

#ifdef ENABLE_AD1848_LOG
int ad1848_do_log = ENABLE_AD1848_LOG;

static void
ad1848_log(const char *fmt, ...)
{
    va_list ap;

    if (ad1848_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define ad1848_log(fmt, ...)
#endif

static int    ad1848_vols_7bits[128];
static double ad1848_vols_5bits_aux_gain[32];
static double ad1848_adc_gain[16];

/* Borrowed from ffmpeg. */
static const int8_t adpcm_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};
static const int16_t adpcm_step_table[89] = {
        7,     8,     9,    10,    11,    12,    13,    14,    16,    17,
       19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
       50,    55,    60,    66,    73,    80,    88,    97,   107,   118,
      130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
      337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
      876,   963,  1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
     2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
     5894,  6484,  7132,  7845,  8630,  9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static void
ad1848_irq(ad1848_t *ad1848, int level)
{
    if (ad1848->irq_update)
        ad1848->irq_update(ad1848->irq_priv, level);
    else if (level)
        picint(1 << ad1848->irq);
    else
        picintc(1 << ad1848->irq);
}

void
ad1848_setirq(ad1848_t *ad1848, int irq)
{
    ad1848_log("AD1848: setirq(%d)\n", irq);
    ad1848->irq = irq;
}

void
ad1848_setdma(ad1848_t *ad1848, int newdma)
{
    ad1848_log("AD1848: setdma(%d)\n", newdma);
    ad1848->dma = newdma;
}

void
ad1848_setdma2(ad1848_t *ad1848, int newdma)
{
    ad1848_log("AD1848: setdma2(%d)\n", newdma);
    ad1848->dma2 = newdma;
}

/* On the CS4235, the internal FM goes into DAC2 (data sheet, X6/X7): it is
   scaled by X19, muted by X6/X7 and set by DAC2's volume (I18/I19), with
   11111 as mute. */
static void
ad1848_cs4235_fm_volume(ad1848_t *ad1848)
{
    /* X19 FMS2-FMS0; 000 and 001 are not defined, taken as 0 dB. */
    static const double fms_db[8] = { 0.0, 0.0, 0.0, 6.0, -12.0, -6.0, 12.0, 18.0 };
    const double        scale     = pow(10.0, fms_db[(ad1848->xregs[19] >> 4) & 0x07] / 20.0);

    for (int channel = 0; channel < 2; channel++) {
        const uint8_t dac2 = ad1848->regs[18 | channel];
        int           vol  = 0;

        if (!(ad1848->xregs[6 | channel] & 0x80) && !(dac2 & 0x80) && ((dac2 & 0x1f) != 0x1f))
            vol = (int) (ad1848_vols_5bits_aux_gain[dac2 & 0x1f] * scale);

        if (channel)
            ad1848->fm_vol_r = vol;
        else
            ad1848->fm_vol_l = vol;
    }
}

void
ad1848_updatevolmask(ad1848_t *ad1848)
{
    if ((ad1848->type == AD1848_TYPE_CS4236B) && !(ad1848->xregs[4] & 0x10) && !ad1848->wten)
        ad1848->wave_vol_mask = 0x7f;
    else
        ad1848->wave_vol_mask = 0x3f;
    ad1848_log("AD1848: updatevolmask(%02X)\n", ad1848->wave_vol_mask);

    /* The hardware configuration sets X6/X7 and X19 on the CS4235. */
    if (ad1848->type == AD1848_TYPE_CS4235)
        ad1848_cs4235_fm_volume(ad1848);
}

double low_fir_ad1848_coef[SB16_NCoef];

static __inline double
sinc(double x)
{
    return sin(M_PI * x) / (M_PI * x);
}

static void
recalc_ad1848_filter(const int playback_freq, void *priv)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;

    /* The DAC's interpolation filter, as far as it reaches below half the playback rate (the host rate follows
       the playback rate). Fitted to the datasheet plots: the AD1848K is flat up to 0.46 Fs and 5 dB down at
       0.49 Fs; the CS4231A starts to fall at 0.40 Fs and is 2.5 dB down at 0.45 Fs and 8.6 dB at 0.49 Fs, a
       gentler slope that takes a shorter window. The InterWave's codec has a filter of its own (AMD's data
       sheet: passband to 0.45 Fs, stopband from 0.55 Fs), fitted to a real UltraSound PnP: level at
       0.4375 Fs, 2.4 dB down at 0.469 Fs and 7.1 dB at 0.484 Fs. */
    const int    is_ad1848 = (ad1848->type == AD1848_TYPE_DEFAULT);
    const int    is_iw     = (ad1848->type == AD1848_TYPE_INTERWAVE);
    const double fC        = is_ad1848 ? 0.485 : (is_iw ? 0.4805 : 0.4725);
    const int    taps      = (is_ad1848 || is_iw) ? SB16_NCoef : 35;
    const int    first     = (SB16_NCoef - taps) / 2;
    int          n;

    (void) playback_freq;

    for (n = 0; n < SB16_NCoef; n++) {
        const int k = n - first;

        if ((k < 0) || (k >= taps)) {
            low_fir_ad1848_coef[n] = 0.0;
            continue;
        }

        /* Blackman window */
        const double w = 0.42 - (0.5 * cos((2.0 * k * M_PI) / (double) (taps - 1))) +
                     (0.08 * cos((4.0 * k * M_PI) / (double) (taps - 1)));
        /* Sinc filter */
        const double h = sinc(2.0 * fC * ((double) n - ((double) (SB16_NCoef - 1) / 2.0)));

        /* Create windowed-sinc filter */
        low_fir_ad1848_coef[n] = w * h;
    }

    low_fir_ad1848_coef[(SB16_NCoef - 1) / 2] = 1.0;

    double gain = 0.0;
    for (n = 0; n < SB16_NCoef; n++)
        gain += low_fir_ad1848_coef[n];

    /* Normalise filter, to produce unity gain */
    for (n = 0; n < SB16_NCoef; n++)
        low_fir_ad1848_coef[n] /= gain;
}

/* The codec timer's unit in microseconds, by the crystal I8 selects. The
   CS4231's are 9.969 and 9.92; a real UltraSound PnP counts in 9.928 us (244
   periods of 24.576 MHz) and 9.915 us. */
static double
ad1848_timer_unit(const ad1848_t *ad1848)
{
    if (ad1848->type == AD1848_TYPE_INTERWAVE)
        return (ad1848->regs[8] & 1) ? 9.915 : 9.928;

    return (ad1848->regs[8] & 1) ? 9.92 : 9.969;
}

static double
ad1848_get_default_freq(ad1848_t *ad1848)
{
    double freq = (ad1848->regs[8] & 1) ? 16934400.0 : 24576000.0;

    switch ((ad1848->regs[8] >> 1) & 7) {
        default:
            break;

        case 0:
            freq /= 3072.0;
            break;
        case 1:
            freq /= 1536.0;
            break;
        case 2:
            freq /= 896.0;
            break;
        case 3:
            freq /= 768.0;
            break;
        case 4:
            freq /= 448.0;
            break;
        case 5:
            freq /= 384.0;
            break;
        case 6:
            freq /= 512.0;
            break;
        case 7:
            freq /= 2560.0;
            break;
    }

    recalc_ad1848_filter(freq, ad1848);
    ad1848_log("AD1848: Frequency %f through default path\n", freq);

    return freq;
}

static double
ad1848_get_default_rec_freq(ad1848_t *ad1848)
{
    double freq = (ad1848->regs[28] & 1) ? 16934400.0 : 24576000.0;

    switch ((ad1848->regs[28] >> 1) & 7) {
        default:
            break;

        case 0:
            freq /= 3072.0;
            break;
        case 1:
            freq /= 1536.0;
            break;
        case 2:
            freq /= 896.0;
            break;
        case 3:
            freq /= 768.0;
            break;
        case 4:
            freq /= 448.0;
            break;
        case 5:
            freq /= 384.0;
            break;
        case 6:
            freq /= 512.0;
            break;
        case 7:
            freq /= 2560.0;
            break;
    }

    ad1848_log("AD1848: Record frequency %f through InterWave Mode3 path\n", freq);

    return freq;
}

/* CS4236B+ independent sample rate select (X12 capture, X13 playback). */
static double
ad1848_cs4236b_freq(uint8_t sel)
{
    double freq = 16934400.0;

    switch (sel) {
        default:
            freq /= 16.0 * MAX(sel, 21);
            break;
        case 1:
            freq /= 353.0;
            break;
        case 2:
            freq /= 529.0;
            break;
        case 3:
            freq /= 617.0;
            break;
        case 4:
            freq /= 1058.0;
            break;
        case 5:
            freq /= 1764.0;
            break;
        case 6:
            freq /= 2117.0;
            break;
        case 7:
            freq /= 2558.0;
            break;
    }

    return freq;
}

/* Timer period for capture: its own rate on an InterWave in Mode 3 and on a
   CS4236B+ with independent sample rates enabled, else the playback rate's. */
static uint64_t
ad1848_rec_latch(const ad1848_t *ad1848)
{
    if (ad1848->iw_mode3 || ((ad1848->type >= AD1848_TYPE_CS4232) && (ad1848->xregs[11] & 0x20)))
        return ad1848->rec_timer_latch;

    return ad1848->timer_latch;
}

static void
ad1848_updatefreq(ad1848_t *ad1848)
{
    double  freq;
    double  rec_freq = 0; /* separate capture rate, 0 when capture follows playback */

    if (ad1848->type >= AD1848_TYPE_CS4232) {
        if (ad1848->xregs[11] & 0x20) { /* CS4236B+ only */
            freq = ad1848_cs4236b_freq(ad1848->xregs[13]);
            /* X12 sets the capture rate on its own; its dividers stop at 192. */
            rec_freq = ad1848_cs4236b_freq(MIN(ad1848->xregs[12], 192));

            recalc_ad1848_filter(freq, ad1848);
            ad1848_log("AD1848: Frequency %f through CS4236B+ path\n", freq);
        } else if (ad1848->regs[22] & 0x80) {
            const uint8_t set = (ad1848->regs[22] >> 1) & 0x3f;
            freq = (ad1848->regs[22] & 1) ? 33868800.0 : 49152000.0;
            switch (ad1848->regs[10] & 0x30) {
                default:
                    break;

                case 0x00:
                    freq /= 128 * set;
                    break;
                case 0x10:
                    freq /= 64 * set;
                    break;
                case 0x20:
                    freq /= 256 * set;
                    break;
            }

            recalc_ad1848_filter(freq, ad1848);
            ad1848_log("AD1848: Frequency %f through CS4232+ path\n", freq);
        } else
            freq = ad1848_get_default_freq(ad1848);
    } else if (ad1848->type == AD1848_TYPE_INTERWAVE && ad1848->iw_mode3) {
        if (!(ad1848->regs[17] & 0x04))
            freq = ad1848_get_default_freq(ad1848);
        else {
            uint32_t pcs = (ad1848->regs[8] & 1) ? 16934400.0 : 24576000.0;
            freq = pcs / (16 * (48+ad1848->regs[29]));
            recalc_ad1848_filter(freq, ad1848);
        }
        rec_freq = ad1848_get_default_rec_freq(ad1848);
    } else
        freq = ad1848_get_default_freq(ad1848);

    ad1848->freq        = (int) trunc(freq);
    ad1848->timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) ad1848->freq));
    ad1848->rec_freq        = (int) trunc(rec_freq);
    ad1848->rec_timer_latch = ad1848->rec_freq ? (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) ad1848->rec_freq)) : 0;

    /* Drivers set the rate before they start playback, so that the source
       runs at it from the first sample on. */
    sound_source_set_rate(ad1848->src, (double) ad1848->freq);
}

void
ad1848_set_source(ad1848_t *ad1848, void *src)
{
    ad1848->src = src;
    sound_source_set_rate(ad1848->src, (double) ad1848->freq);
}

/* The InterWave's codec is not a CS4231 in every register (InterWave Programmer's
   Guide, chapter 13; read back on a real UltraSound PnP): some bits are not there,
   some are mode 3's alone, and the formats, the configuration and the record format
   take a write only with the mode change enable bit. These are the bits of the
   indexed register that a write changes now. */
static uint8_t
ad1848_iw_write_mask(const ad1848_t *ad1848)
{
    const int mode3 = ad1848->iw_mode3;

    switch (ad1848->index) {
        case 8:
            return ad1848->mce ? 0xff : 0x00;

        case 9: /* the two enables are free */
            return ad1848->mce ? 0xcf : 0x03;

        case 10:
            return 0xca;

        case 16:
            return mode3 ? 0xf1 : 0xc1;

        case 17:
            return mode3 ? 0xf7 : 0x01;

        case 22 ... 23: /* the microphone's gain, the output attenuation and */
        case 25:        /* the variable frequency are mode 3's: what mode 3   */
        case 27:        /* wrote stays in effect in the other modes           */
        case 29:
            return mode3 ? 0xff : 0x00;

        case 26:
            return mode3 ? 0xff : 0xdf;

        case 28: /* mode 2 has the format alone, at the playback rate */
            return ad1848->mce ? (mode3 ? 0xff : 0xf0) : 0x00;

        default:
            break;
    }

    return 0xff;
}

/* What those registers read as in mode 2, where most of mode 3's is hidden: the
   output attenuation's place is the CS4231's version register. */
static uint8_t
ad1848_iw_mode2_read(const ad1848_t *ad1848, uint8_t val)
{
    switch (ad1848->index) {
        case 17:
            return val & 0x01;

        case 22 ... 23:
            return 0x00;

        case 25:
        case 27:
            return 0x80;

        case 26:
            return val & 0xdf;

        case 28:
            return val & 0xf0;

        default:
            break;
    }

    return val;
}

uint8_t
ad1848_read(uint16_t addr, void *priv)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;
    uint8_t   ret    = 0xff;
    uint8_t   temp   = 0;

    switch (addr & 3) {
        case 0: /* Index */
            ret = ad1848->index | ad1848->trd | ad1848->mce;
            break;

        case 1:
            ret = ad1848->regs[ad1848->index];
            if ((ad1848->type == AD1848_TYPE_INTERWAVE) && !ad1848->iw_mode3)
                ret = ad1848_iw_mode2_read(ad1848, ret);
            switch (ad1848->index) {
                case 11:
                    if (ad1848->type == AD1848_TYPE_INTERWAVE) {
                        /* The calibration bit is an emulation: up when the mode
                           change enable bit falls with I9 bit 3 set, down once
                           this register has been read. */
                        ad1848->regs[11] &= ~0x20;
                        break;
                    }
                    ret ^= 0x20;
                    ad1848->regs[ad1848->index] = ret;
                    break;

                case 18 ... 19:
                    if (ad1848->type >= AD1848_TYPE_CS4236B) {
                        if ((ad1848->xregs[4] & 0x14) == 0x14)               /* FM remapping */
                            ret = ad1848->xregs[6 | (ad1848->index & 1)];    /* real FM volume on registers 6 and 7 */
                        else if (ad1848->wten && !(ad1848->xregs[4] & 0x08)) /* wavetable remapping */
                            ret = ad1848->xregs[16 | (ad1848->index & 1)];   /* real wavetable volume on registers 16 and 17 */
                    }
                    break;

                case 20 ... 21:
                    /* Backdoor to the Control/RAM registers on CS4235+. */
                    if ((ad1848->type >= AD1848_TYPE_CS4235) && (ad1848->xregs[18] & 0x80))
                        ret = ad1848->cram_read(ad1848->index - 15, ad1848->cram_priv);
                    break;

                case 23:
                    if ((ad1848->type >= AD1848_TYPE_CS4236B) && (ad1848->regs[23] & 0x08)) {
                        ret = ad1848->xregs[ad1848->xindex];
                        switch (ad1848->xindex) {
                            case 0 ... 1:
                                /* Remapped line volume. */
                                ret = ad1848->regs[18 + ad1848->xindex];
                                break;

                            case 23 ... 24:
                            case 29:
                                /* Backdoor to control indirect registers on CS4235+. */
                                if (ad1848->type >= AD1848_TYPE_CS4235) {
                                    temp = ad1848->cram_read(3, ad1848->cram_priv);
                                    ad1848->cram_write(3, (ad1848->xindex == 23) ? 2 : ((ad1848->xindex == 24) ? 8 : 9), ad1848->cram_priv);
                                    ret = ad1848->cram_read(4, ad1848->cram_priv);
                                    ad1848->cram_write(3, temp, ad1848->cram_priv);
                                }
                                break;

                            case 26 ... 28:
                            case 30:
                                /* Backdoor to control registers on CS4235+. */
                                if (ad1848->type >= AD1848_TYPE_CS4235)
                                    ret = ad1848->cram_read((ad1848->xindex == 30) ? 7 : (ad1848->xindex - 26), ad1848->cram_priv);
                                break;

                            default:
                                break;
                        }
                        ad1848_log("AD1848: read(X%d) = %02X\n", ad1848->xindex, ret);
                        return ret;
                    }
                    break;

                default:
                    break;
            }
            ad1848_log("AD1848: read(I%d) = %02X\n", ad1848->index, ret);
            return ret;

        case 2:
            ret = ad1848->status;
            /* PRDY: the playback PIO data register can take a sample */
            if (ad1848->fifo_enable && !fifo_get_full(ad1848->play_fifo))
                ret |= 0x02;
            if (ad1848->regs[11] & 0xc0) {
                ret |= 0x10;
                ad1848->regs[11] &= 0x3f;
                ad1848->regs[24] &= 0xfa;
            }
            break;

        default:
            break;
    }

    ad1848_log("AD1848: read(%04X) = %02X\n", addr, ret);

    return ret;
}

void
ad1848_write(uint16_t addr, uint8_t val, void *priv)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;
    uint8_t   temp = 0;
    uint8_t   updatefreq = 0;
    double    i8_timebase = 0;

    switch (addr & 3) {
        case 0: /* Index */
            if (((ad1848->regs[12] & 0x40) && (ad1848->type >= AD1848_TYPE_CS4231)) || ((ad1848->type == AD1848_TYPE_OPTI930) && (ad1848->opti930_mode2)))
                ad1848->index = val & 0x1f; /* cs4231a extended mode enabled */
            else
                ad1848->index = val & 0x0f; /* ad1848/cs4248 mode TODO: some variants/clones DO NOT mirror, just ignore the writes? */
            if (ad1848->type >= AD1848_TYPE_CS4236B)
                ad1848->regs[23] &= ~0x08; /* clear XRAE */
            if ((ad1848->type == AD1848_TYPE_INTERWAVE) && ad1848->mce && !(val & 0x40) && (ad1848->regs[9] & 0x08))
                ad1848->regs[11] |= 0x20; /* the calibration that is not done */
            ad1848->trd = val & 0x20;
            ad1848->mce = val & 0x40;
            break;

        case 1:
            if (ad1848->type == AD1848_TYPE_INTERWAVE) {
                const uint8_t mask = ad1848_iw_write_mask(ad1848);

                /* a format written in mode 1 has bit 7 clear */
                if ((ad1848->index == 8) && !(ad1848->regs[12] & 0x40))
                    val &= 0x7f;
                val = (val & mask) | (ad1848->regs[ad1848->index] & ~mask);
            }
            switch (ad1848->index) {
                case 10:
                    /* The InterWave's interrupt enable gates the line:
                       cleared, the line falls and the status stays. */
                    if (ad1848->type == AD1848_TYPE_INTERWAVE)
                        ad1848_irq(ad1848, (ad1848->status & 0x01) && (val & 0x02));
                    if (ad1848->type < AD1848_TYPE_CS4232)
                        break;
                    fallthrough;

                case 8:
                    updatefreq = 1;
                    break;

                case 9:
                    if (!ad1848->enable && (val & 0x41) == 0x01) {
                        ad1848->adpcm_pos = 0;
                        ad1848->adpcm_predictor[0] = ad1848->adpcm_predictor[1] = 0;
                        ad1848->adpcm_step_index[0] = ad1848->adpcm_step_index[1] = 0;
                        ad1848->dma_ff = 0;
                        if (ad1848->timer_latch)
                            timer_set_delay_u64(&ad1848->timer_count, ad1848->timer_latch);
                        else
                            timer_set_delay_u64(&ad1848->timer_count, TIMER_USEC);
                    }
                    if (!ad1848->fifo_enable && (val & 0x41) == 0x41) {
                        ad1848->adpcm_pos = 0;
                        ad1848->adpcm_predictor[0] = ad1848->adpcm_predictor[1] = 0;
                        ad1848->adpcm_step_index[0] = ad1848->adpcm_step_index[1] = 0;
                        ad1848->dma_ff = 0;
                        if (ad1848->timer_latch)
                            timer_set_delay_u64(&ad1848->fifo_play_timer, ad1848->timer_latch);
                        else
                            timer_set_delay_u64(&ad1848->fifo_play_timer, TIMER_USEC);
                    }
                    ad1848->enable = ((val & 0x41) == 0x01);
                    ad1848->fifo_enable = ((val & 0x41) == 0x41);
                    if (!ad1848->rec_enable && (val & 0x82) == 0x02) {
                        ad1848->adpcm_pos = 0;
                        ad1848->adpcm_predictor[0] = ad1848->adpcm_predictor[1] = 0;
                        ad1848->adpcm_step_index[0] = ad1848->adpcm_step_index[1] = 0;
                        ad1848->rec_dma_ff = 0;
                        memset(ad1848->record_buffer, 0, sizeof(ad1848->record_buffer));
                        /* The InterWave's ADC has its first sample a
                           fraction of a period after the enable: on a real
                           UltraSound PnP a record count of N interrupts
                           N + 0.03 to N + 0.18 periods after it, and every
                           N + 1 from there. */
                        if (ad1848->type == AD1848_TYPE_INTERWAVE)
                            timer_set_delay_u64(&ad1848->rec_timer_count, ad1848_rec_latch(ad1848) ? (ad1848_rec_latch(ad1848) >> 3) : TIMER_USEC);
                        else if (ad1848_rec_latch(ad1848))
                            timer_set_delay_u64(&ad1848->rec_timer_count, ad1848_rec_latch(ad1848));
                        else
                            timer_set_delay_u64(&ad1848->rec_timer_count, TIMER_USEC);
                    }
                    ad1848->rec_enable = ((val & 0x82) == 0x02);
                    if (!ad1848->enable) {
                        timer_disable(&ad1848->timer_count);
                    }
                    if (!ad1848->fifo_enable)
                        timer_disable(&ad1848->fifo_play_timer);
                    if (!ad1848->fifo_enable && !ad1848->enable)
                        ad1848->out_l = ad1848->out_r = 0;
                    if (!ad1848->rec_enable)
                        timer_disable(&ad1848->rec_timer_count);
                    break;

                case 11:
                    goto readonly_i;

                case 12:
                    /* The InterWave enters its mode 3 on 6Ch alone: bit 5 is
                       low after any other value. */
                    if ((ad1848->type == AD1848_TYPE_INTERWAVE) && (val != 0x6c))
                        val &= ~0x20;
                    if (ad1848->type >= AD1848_TYPE_CS4248) {
                        ad1848->regs[12] = 0x80 | (val & 0x60) | (ad1848->regs[12] & 0x0f);
                        if ((ad1848->type >= AD1848_TYPE_CS4231) && (ad1848->type < AD1848_TYPE_CS4235)) {
                            if (val & 0x40)
                                ad1848->fmt_mask |= 0x80;
                            else
                                ad1848->fmt_mask &= ~0x80;
                        }
                    }
                    if ((ad1848->type == AD1848_TYPE_INTERWAVE) && ((val & 0x60) == 0x60))
                        ad1848->iw_mode3 = 1;
                    else
                        ad1848->iw_mode3 = 0;
                    goto readonly_i;

                case 14:
                    ad1848->count = ad1848->regs[15] | (val << 8);
                    /* Record and playback counters are shared in MODE1 (on
                       the InterWave there alone, also with one DMA channel) */
                    if ((!((ad1848->regs[12] & 0x40) && (ad1848->type >= AD1848_TYPE_CS4231)) && !((ad1848->type == AD1848_TYPE_OPTI930) && (ad1848->opti930_mode2))) || ((ad1848->regs[9] & 0x04) && (ad1848->type != AD1848_TYPE_INTERWAVE)))
                        ad1848->rec_count = ad1848->count;
                    break;

                case 16:
                    if ((ad1848->type >= AD1848_TYPE_CS4231) && (ad1848->type < AD1848_TYPE_CS4235)) {
                        if (val & 0x40) {
                            ad1848_log("Timer Enable\n");
                            ad1848_log("Timer value: %04X\n", ((ad1848->regs[21] << 8) + (ad1848->regs[20])));
                            i8_timebase = ad1848_timer_unit(ad1848);
                            ad1848->irq_timer_count = (ad1848->regs[21] << 8) + ad1848->regs[20];
                            timer_set_delay_u64(&ad1848->cs4231a_irq_timer, (i8_timebase * TIMER_USEC));
                        }
                        else {
                            ad1848_log("Timer Disable\n");
                            timer_disable(&ad1848->cs4231a_irq_timer);
                        }
                    }
                    break;

                case 17:
                    if (val & 0x08)
                        ad1848->adpcm_predictor[0] = ad1848->adpcm_predictor[1] = 0;
                    /* bit 2: the InterWave's variable frequency, at once */
                    if (ad1848->type == AD1848_TYPE_INTERWAVE)
                        updatefreq = 1;
                    break;

                case 18 ... 19:
                    if (ad1848->type >= AD1848_TYPE_CS4236B) {
                        if (ad1848->type >= AD1848_TYPE_CS4235) {
                            if (ad1848->xregs[18] & 0x20)              /* AUX1 remapping */
                                ad1848->regs[ad1848->index & 3] = val; /* also controls AUX1 on registers 2 and 3 */
                            ad1848->regs[ad1848->index] = val;         /* DAC2 volume, with the FM in it */
                            ad1848_cs4235_fm_volume(ad1848);
                        } else {
                            temp = 0;
                            if ((ad1848->xregs[4] & 0x14) == 0x14) {          /* FM remapping */
                                ad1848->xregs[6 | (ad1848->index & 1)] = val; /* real FM volume on extended registers 6 and 7 */
                                temp                                   = 1;

                                if (ad1848->index == 18) {
                                    if (val & 0x80)
                                        ad1848->fm_vol_l = 0;
                                    else
                                        ad1848->fm_vol_l = ad1848_vols_7bits[val & 0x3f];
                                } else {
                                    if (val & 0x80)
                                        ad1848->fm_vol_r = 0;
                                    else
                                        ad1848->fm_vol_r = ad1848_vols_7bits[val & 0x3f];
                                }
                            }
                            if (ad1848->wten && !(ad1848->xregs[4] & 0x08)) {  /* wavetable remapping */
                                ad1848->xregs[16 | (ad1848->index & 1)] = val; /* real wavetable volume on extended registers 16 and 17 */
                                temp                                    = 1;
                            }

                            /* Stop here if any remapping is enabled. */
                            if (temp)
                                goto readonly_i;
                        }

                    }
                    if ((ad1848->type >= AD1848_TYPE_CS4232) && (ad1848->type <= AD1848_TYPE_CS4236)) {
                        if (ad1848->index == 18) {
                            if (val & 0x80)
                                ad1848->fm_vol_l = 0;
                            else
                                ad1848->fm_vol_l = (int) ad1848_vols_5bits_aux_gain[val & 0x1f];
                        } else {
                            if (val & 0x80)
                                ad1848->fm_vol_r = 0;
                            else
                                ad1848->fm_vol_r = (int) ad1848_vols_5bits_aux_gain[val & 0x1f];
                        }
                    }
                    break;

                case 20 ... 21:
                    /* Backdoor to the Control/RAM registers on CS4235+. */
                    if ((ad1848->type >= AD1848_TYPE_CS4235) && (ad1848->xregs[18] & 0x80)) {
                        ad1848->cram_write(ad1848->index - 15, val, ad1848->cram_priv);
                        val = ad1848->regs[ad1848->index];
                    }
                    break;

                case 22:
                    updatefreq = 1;
                    break;

                case 23:
                    if ((ad1848->type >= AD1848_TYPE_CS4236B) && ((ad1848->regs[12] & 0x60) == 0x60)) {
                        if (!(ad1848->regs[23] & 0x08)) { /* existing (not new) XRAE is clear */
                            ad1848->xindex = ((val & 0x04) << 2) | (val >> 4);
                            break;
                        }

                        switch (ad1848->xindex) {
                            case 0 ... 1:
                                if (ad1848->type < AD1848_TYPE_CS4235) {
                                    /* Remapped line volume. */
                                    ad1848->regs[18 | ad1848->xindex] = val;
                                }
                                break;

                            case 6 ... 7:
                                if (ad1848->type >= AD1848_TYPE_CS4235) {
                                    /* FM mute only */
                                    ad1848->xregs[ad1848->xindex] = val;
                                    ad1848_cs4235_fm_volume(ad1848);
                                } else
                                    ad1848_set_fm_volume(ad1848, ad1848->xindex & 1, val, 1);
                                break;

                            case 19:
                                if (ad1848->type >= AD1848_TYPE_CS4235) {
                                    /* FM volume scaling */
                                    ad1848->xregs[19] = val;
                                    ad1848_cs4235_fm_volume(ad1848);
                                }
                                break;

                            case 11 ... 13:
                                updatefreq = 1;
                                break;

                            case 23 ... 24:
                            case 29:
                                /* Backdoor to control indirect registers on CS4235+. */
                                if (ad1848->type >= AD1848_TYPE_CS4235) {
                                    temp = ad1848->cram_read(3, ad1848->cram_priv);
                                    ad1848->cram_write(3, (ad1848->xindex == 23) ? 2 : ((ad1848->xindex == 24) ? 8 : 9), ad1848->cram_priv);
                                    ad1848->cram_write(4, val, ad1848->cram_priv);
                                    ad1848->cram_write(3, temp, ad1848->cram_priv);
                                }
                                break;

                            case 25:
                                goto readonly_x;

                            case 26 ... 28:
                            case 30:
                                /* Backdoor to control registers on CS4235+. */
                                if (ad1848->type >= AD1848_TYPE_CS4235)
                                    ad1848->cram_write((ad1848->xindex == 30) ? 7 : (ad1848->xindex - 26), val, ad1848->cram_priv);
                                break;

                            default:
                                break;
                        }
                        ad1848->xregs[ad1848->xindex] = val;

                        if (updatefreq)
                            ad1848_updatefreq(ad1848);

readonly_x:
                        ad1848_log("AD1848: write(X%d, %02X)\n", ad1848->xindex, val);
                        return;
                    }
                    if (ad1848->type == AD1848_TYPE_CS4231) /* I23 is reserved and read-only on CS4231 non-A */
                        goto readonly_i;
                    if ((ad1848->type >= AD1848_TYPE_CS4232) && (ad1848->type <= AD1848_TYPE_CS4236)) /* I23 bits 7-1 are read-only on CS4231A/4232/4236 non-B, Win2k relies on this for detection */
                        val = (val & 0x01);
                    break;

                case 24:
                    val = ad1848->regs[24] & ((val & 0x70) | 0x0f);
                    if (!(val & 0x70)) {
                        ad1848->status &= 0xfe;
                        ad1848_irq(ad1848, 0);
                    }
                    break;

                case 25:
                    if (ad1848->type != AD1848_TYPE_INTERWAVE)
                        goto readonly_i;
                case 27:
                    if ((ad1848->type != AD1848_TYPE_CS4232) && (ad1848->type != AD1848_TYPE_CS4236) && (ad1848->type != AD1848_TYPE_INTERWAVE))
                        goto readonly_i;
                    break;
                case 28:
                    if (ad1848->type == AD1848_TYPE_INTERWAVE)
                        updatefreq = 1;
                    break;
                case 29:
                    if ((ad1848->type != AD1848_TYPE_CS4232) && (ad1848->type != AD1848_TYPE_CS4236) && (ad1848->type != AD1848_TYPE_INTERWAVE))
                        goto readonly_i;
                    if (ad1848->type == AD1848_TYPE_INTERWAVE)
                        updatefreq = 1;
                    break;

                case 30:
                    ad1848->rec_count = ad1848->regs[31] | (val << 8);
                    break;

                default:
                    break;
            }
            ad1848->regs[ad1848->index] = val;

            if (updatefreq)
                ad1848_updatefreq(ad1848);

            if (ad1848->cd_vol_reg > -1) {
                if (ad1848->regs[ad1848->cd_vol_reg] & 0x80)
                    ad1848->cd_vol_l = 0;
                else
                    ad1848->cd_vol_l = ad1848_vols_5bits_aux_gain[ad1848->regs[ad1848->cd_vol_reg] & 0x1f];
                if (ad1848->regs[ad1848->cd_vol_reg + 1] & 0x80)
                    ad1848->cd_vol_r = 0;
                else
                    ad1848->cd_vol_r = ad1848_vols_5bits_aux_gain[ad1848->regs[ad1848->cd_vol_reg + 1] & 0x1f];
            }

readonly_i:
            ad1848_log("AD1848: write(I%d, %02X)\n", ad1848->index, val);
            return;

        case 2:
            /* A status write acknowledges the interrupt and deasserts INT. */
            if (ad1848->status & 0x01)
                ad1848_irq(ad1848, 0);
            ad1848->status &= 0xfe;
            ad1848->regs[24] &= 0x0f;
            break;

        case 3:
            if (!fifo_get_full(ad1848->play_fifo))
                fifo_write(val, ad1848->play_fifo);
            break;

        default:
            break;
    }

    ad1848_log("AD1848: write(%04X, %02X)\n", addr, val);
}

void
ad1848_update_cd_vol(ad1848_t *ad1848)
{
    if (ad1848->cd_vol_reg > -1) {
        if (ad1848->regs[ad1848->cd_vol_reg] & 0x80)
            ad1848->cd_vol_l = 0;
        else
            ad1848->cd_vol_l = ad1848_vols_5bits_aux_gain[ad1848->regs[ad1848->cd_vol_reg] & 0x1f];
        if (ad1848->regs[ad1848->cd_vol_reg + 1] & 0x80)
            ad1848->cd_vol_r = 0;
        else
            ad1848->cd_vol_r = ad1848_vols_5bits_aux_gain[ad1848->regs[ad1848->cd_vol_reg + 1] & 0x1f];
    }
}

void
ad1848_speed_changed(ad1848_t *ad1848)
{
    ad1848->timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) ad1848->freq));
    if (ad1848->rec_freq)
        ad1848->rec_timer_latch = (uint64_t) ((double) TIMER_USEC * (1000000.0 / (double) ad1848->rec_freq));
}

void
ad1848_update(ad1848_t *ad1848)
{
    const int clk = SOUND_CLOCK(ad1848->clock, sound_pos_global);

    for (; ad1848->pos < clk; ad1848->pos++) {
        ad1848->buffer[ad1848->pos * 2]     = ad1848->out_l;
        ad1848->buffer[ad1848->pos * 2 + 1] = ad1848->out_r;
    }
}

/* The playback format as it plays. The InterWave plays its two reserved
   formats (100 and 111) as 8-bit samples. */
static uint8_t
ad1848_play_format(const ad1848_t *ad1848)
{
    const uint8_t fmt = ad1848->regs[8] & ad1848->fmt_mask;

    if ((ad1848->type == AD1848_TYPE_INTERWAVE) && (((fmt & 0xe0) == 0x80) || ((fmt & 0xe0) == 0xe0)))
        return fmt & 0x10;

    return fmt;
}

static int16_t
ad1848_process_mulaw(uint8_t byte)
{
    byte        = ~byte;
    int temp    = (((byte & 0x0f) << 3) + 0x84);
    temp <<= ((byte & 0x70) >> 4);
    temp = (byte & 0x80) ? (0x84 - temp) : (temp - 0x84);
    if (temp > 32767)
        return 32767;
    else if (temp < -32768)
        return -32768;
    return (int16_t) temp;
}

static uint8_t
ad1848_encode_mulaw(int16_t sample)
{
    uint8_t sign = 0x00;
    uint16_t mask = 0x1000;
    uint8_t position = 12;
    uint8_t lsb = 0;
    if (sample < 0) {
        sample = -sample;
        sign = 0x80;
    }
    sample += 33;
    if (sample > 0x1fff)
        sample = 0x1fff;
    for (; ((sample & mask) != mask && position >= 5); mask >>= 1, position--);
    lsb = (sample >> (position - 4)) & 0x0f;
    return (~(sign | ((position - 5) << 4) | lsb));
}

static int16_t
ad1848_process_alaw(uint8_t byte)
{
    byte ^= 0x55;
    int           dec = ((byte & 0x0f) << 4);;
    const int     seg = (int) ((byte & 0x70) >> 4);
    switch (seg) {
        default:
            dec |= 0x108;
            dec <<= seg - 1;
            break;

        case 0:
            dec |= 0x8;
            break;

        case 1:
            dec |= 0x108;
            break;
    }
    return (int16_t) ((byte & 0x80) ? dec : -dec);
}

static uint8_t
ad1848_encode_alaw(int16_t sample)
{
    uint16_t mask = 0x800;
    uint8_t sign = 0x00;
    uint8_t position = 11;
    uint8_t lsb = 0;
    if (sample < 0) {
        sample = -sample;
        sign = 0x80;
    }
    if (sample > 0xfff)
        sample = 0xfff;
    for (; ((sample & mask) != mask && position >= 5); mask >>= 1, position--);
    lsb = (sample >> ((position == 4) ? 1 : (position - 4))) & 0x0f;
    return (sign | ((position - 4) << 4) | lsb) ^ 0x55;
}

static uint32_t
ad1848_dma_channel_read(ad1848_t *ad1848, int channel)
{
    uint32_t ret;

    if (channel >= 4) {
       if (ad1848->dma_ff) {
           ret = (ad1848->dma_data & 0xff00) >> 8;
           ret |= (ad1848->dma_data & 0xffff0000);
       } else {
           ad1848->dma_data = dma_channel_read(channel);

           if (ad1848->dma_data == DMA_NODATA)
               return DMA_NODATA;

           ret = ad1848->dma_data & 0xff;
       }

       ad1848->dma_ff = !ad1848->dma_ff;
    } else
        ret = dma_channel_read(channel);

    return ret;
}

static int16_t
ad1848_process_adpcm(ad1848_t *ad1848, int channel)
{
    int temp;
    if (ad1848->adpcm_pos++ & 1) {
        temp = ad1848->adpcm_data >> 4;
    } else {
        if ((ad1848->regs[9] & 0x41) == 0x41)
            ad1848->adpcm_data = fifo_read(ad1848->play_fifo);
        else
            ad1848->adpcm_data = ad1848_dma_channel_read(ad1848, ad1848->dma);
        temp               = ad1848->adpcm_data & 0x0f;
    }

    int step       = adpcm_step_table[ad1848->adpcm_step_index[channel]];
    int step_index = ad1848->adpcm_step_index[channel] + adpcm_index_table[temp];
    if (step_index < 0)
        step_index = 0;
    else if (step_index > 88)
        step_index = 88;

    int diff      = ((2 * (temp & 7) + 1) * step) >> 3;
    int predictor = ad1848->adpcm_predictor[channel] + ((temp & 8) ? -diff : diff);
    if (predictor < -32768)
        predictor = -32768;
    else if (predictor > 32767)
        predictor = 32767;
    ad1848->adpcm_predictor[channel]  = predictor;
    ad1848->adpcm_step_index[channel] = step_index;

    return (int16_t) predictor;
}

static void
ad1848_record_resync(ad1848_t *ad1848)
{
    int pos = (ad1848->record_pos_write_mic - AD1848_REC_SAFEFTY_MARGIN) & 0xFFFF;

    ad1848->record_pos_read = pos;

    for (int i = 0; i < AD1848_REC_SAFEFTY_MARGIN; i++) {
        ad1848->record_buffer[pos] = 0;
        pos                     = (pos + 1) & 0xFFFF;
    }
}

/* What the ADC hears of the board itself, on a board that says what is on
   AUX1. A side on AUX1 (I0/I1 bits 7-6 = 01) takes that input ahead of its
   gain and mute (I2/I3). A side on the mixer's output (11) takes what the
   mixer plays, ahead of the output attenuation: AUX1 after its gain and the
   DAC after its attenuation (I6/I7). The ADC's gain (1.5 dB a code) follows.
   A real UltraSound PnP, whose synthesizer is on AUX1, records a number of
   the synthesizer or of the DAC as the same number that way. The sides on
   the line input and the microphone have the host's samples already. */
static void
ad1848_record_own(ad1848_t *ad1848)
{
    int16_t *frame = &ad1848->record_buffer[ad1848->record_pos_read];
    double   aux[2];
    double   gain[2];

    if (!((ad1848->regs[0] | ad1848->regs[1]) & 0x40))
        return;

    ad1848->aux1_in(ad1848->aux1_priv, &aux[0], &aux[1]);
    ad1848_get_input_gain(ad1848, AD1848_AUX1, &gain[0], &gain[1]);
    for (int ch = 0; ch < 2; ch++) {
        double val = aux[ch];

        if (!(ad1848->regs[ch] & 0x40))
            continue;
        if (ad1848->regs[ch] & 0x80)
            val = (val * gain[ch]) + (double) (ch ? ad1848->out_r : ad1848->out_l);
        val *= ad1848_adc_gain[ad1848->regs[ch] & 0x0f];
        frame[ch] = (val < -32768.0) ? -32768 : ((val > 32767.0) ? 32767 : (int16_t) lrint(val));
    }
}

/* Index bit 5 (transfer request disable) of the InterWave's codec holds DMA
   while the interrupt bit is up: on a real UltraSound PnP the 8237's count
   stands from the interrupt to the write to the status register. */
static int
ad1848_iw_dma_held(const ad1848_t *ad1848)
{
    return (ad1848->type == AD1848_TYPE_INTERWAVE) && ad1848->trd && (ad1848->status & 0x01);
}

/* A sample counter has run out: its interrupt. In its mode 3 the InterWave
   gives it only with the counter's enable in I17 (bit 6 for playback, bit 7
   for recording), as a real UltraSound PnP shows. */
static void
ad1848_count_irq(ad1848_t *ad1848, const int rec)
{
    if ((ad1848->type == AD1848_TYPE_INTERWAVE) && ad1848->iw_mode3 && !(ad1848->regs[17] & (rec ? 0x80 : 0x40)))
        return;

    if (!(ad1848->status & 0x01)) {
        ad1848->status |= 0x01;
        ad1848->regs[24] |= rec ? 0x20 : 0x10;
    }
    ad1848_irq(ad1848, !!(ad1848->regs[10] & 2));
}

static void
ad1848_input_poll(void *priv)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;

    uint8_t mode2_en   = ((ad1848->regs[12] & 0x40) && (ad1848->type >= AD1848_TYPE_CS4231)) || ((ad1848->type == AD1848_TYPE_OPTI930) && (ad1848->opti930_mode2));
    uint8_t fullduplex = mode2_en && !(ad1848->regs[9] & 0x04) && !(ad1848->dma2 == 4);
    uint8_t channel    = fullduplex ? ad1848->dma2 : ad1848->dma;
    uint8_t rec_format = mode2_en ? (ad1848->regs[28] & ad1848->fmt_mask) : (ad1848->regs[8] & ad1848->fmt_mask);

    if (ad1848_rec_latch(ad1848))
        timer_advance_u64(&ad1848->rec_timer_count, ad1848_rec_latch(ad1848));
    else
        timer_advance_u64(&ad1848->rec_timer_count, TIMER_USEC * 1000);

    if (ad1848->rec_enable && !ad1848_iw_dma_held(ad1848)) {
        const int diff = (int) (int16_t) (ad1848->record_pos_write_mic - ad1848->record_pos_read);
        if ((diff <= 0) || (diff > AD1848_REC_MAX_MARGIN))
            ad1848_record_resync(ad1848);
        if (ad1848->aux1_in != NULL)
            ad1848_record_own(ad1848);

        switch (rec_format) {
            case 0x00: /* Mono, 8-bit PCM */
                if ((channel >= 4) && ad1848->rec_dma_ff) {
                    ad1848->rec_dma_data |= (ad1848->record_buffer[ad1848->record_pos_read] & 0xff00);
                    ad1848->rec_dma_data ^= 0x8080;
                    dma_channel_write(channel, ad1848->rec_dma_data);
                } else if ((channel >= 4) && !ad1848->rec_dma_ff)
                    ad1848->rec_dma_data = ((ad1848->record_buffer[ad1848->record_pos_read] >> 8) & 0xff);
                else if (channel <= 3)
                    dma_channel_write(channel, (ad1848->record_buffer[ad1848->record_pos_read] >> 8) ^ 0x80);
                ad1848->record_pos_read += 2;
                ad1848->rec_dma_ff = !ad1848->rec_dma_ff;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0x10: /* Stereo, 8-bit PCM */
                if (channel >= 4)
                    dma_channel_write(channel, (((ad1848->record_buffer[ad1848->record_pos_read] >> 8) & 0xff) | (ad1848->record_buffer[ad1848->record_pos_read + 1] & 0xff00)) ^ 0x8080);
                else {
                    dma_channel_write(channel, (ad1848->record_buffer[ad1848->record_pos_read] >> 8) ^ 0x80);
                    dma_channel_write(channel, (ad1848->record_buffer[ad1848->record_pos_read + 1] >> 8) ^ 0x80);
                }
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0x20: /* Mono, 8-bit Mu-Law */
                if ((channel >= 4) && ad1848->rec_dma_ff) {
                    ad1848->rec_dma_data |= (ad1848_encode_mulaw(ad1848->record_buffer[ad1848->record_pos_read]) << 8);
                    dma_channel_write(channel, ad1848->rec_dma_data);
                } else if ((channel >= 4) && !ad1848->rec_dma_ff)
                    ad1848->rec_dma_data = ad1848_encode_mulaw(ad1848->record_buffer[ad1848->record_pos_read]);
                else if (channel <= 3)
                    dma_channel_write(channel, ad1848_encode_mulaw(ad1848->record_buffer[ad1848->record_pos_read]));
                ad1848->record_pos_read += 2;
                ad1848->rec_dma_ff = !ad1848->rec_dma_ff;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0x30: /* Stereo, 8-bit Mu-Law */
                if (channel >= 4)
                    dma_channel_write(channel, ad1848_encode_mulaw(ad1848->record_buffer[ad1848->record_pos_read]) | (ad1848_encode_mulaw(ad1848->record_buffer[ad1848->record_pos_read + 1]) << 8));
                else {
                    dma_channel_write(channel, ad1848_encode_mulaw(ad1848->record_buffer[ad1848->record_pos_read]));
                    dma_channel_write(channel, ad1848_encode_mulaw(ad1848->record_buffer[ad1848->record_pos_read + 1]));
                }
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0x40: /* Mono, 16-bit PCM little endian */
                if (channel >= 4)
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read]);
                else {
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] & 0xff);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] >> 8);
                }
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0x50: /* Stereo, 16-bit PCM little endian */
                if (channel >= 4) {
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read]);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read + 1]);
                } else {
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] & 0xff);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] >> 8);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read + 1] & 0xff);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read + 1] >> 8);
                }
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0x60: /* Mono, 8-bit A-Law */
                if ((channel >= 4) && ad1848->rec_dma_ff) {
                    ad1848->rec_dma_data |= (ad1848_encode_alaw(ad1848->record_buffer[ad1848->record_pos_read]) << 8);
                    dma_channel_write(channel, ad1848->rec_dma_data);
                } else if ((channel >= 4) && !ad1848->rec_dma_ff)
                    ad1848->rec_dma_data = ad1848_encode_alaw(ad1848->record_buffer[ad1848->record_pos_read]);
                else if (channel <= 3)
                    dma_channel_write(channel, ad1848_encode_alaw(ad1848->record_buffer[ad1848->record_pos_read]));
                ad1848->record_pos_read += 2;
                ad1848->rec_dma_ff = !ad1848->rec_dma_ff;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0x70: /* Stereo, 8-bit A-Law */
                if (channel >= 4)
                    dma_channel_write(channel, ad1848_encode_alaw(ad1848->record_buffer[ad1848->record_pos_read]) | (ad1848_encode_alaw(ad1848->record_buffer[ad1848->record_pos_read + 1]) << 8));
                else {
                    dma_channel_write(channel, ad1848_encode_alaw(ad1848->record_buffer[ad1848->record_pos_read]));
                    dma_channel_write(channel, ad1848_encode_alaw(ad1848->record_buffer[ad1848->record_pos_read + 1]));
                }
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

                /* 0x80 and 0x90 reserved */

            case 0xa0: /* Mono, 4-bit ADPCM */
                if (channel >= 4)
                    dma_channel_write(channel, 0x0000);
                else {
                    if (ad1848->adpcm_pos & 1)
                        dma_channel_write(channel, 0x00);
                }
                ad1848->adpcm_pos++;
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0xb0: /* Stereo, 4-bit ADPCM */
                if (channel >= 4)
                    dma_channel_write(channel, 0x0000);
                else
                    dma_channel_write(channel, 0x00);
                ad1848->adpcm_pos++;
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0xc0: /* Mono, 16-bit PCM big endian */
                if (channel >= 4)
                    dma_channel_write(channel, ((ad1848->record_buffer[ad1848->record_pos_read] & 0xff) << 8) | (ad1848->record_buffer[ad1848->record_pos_read] >> 8));
                else {
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] >> 8);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] & 0xff);
                }
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

            case 0xd0: /* Stereo, 16-bit PCM big endian */
                if (channel >= 4) {
                    dma_channel_write(channel, ((ad1848->record_buffer[ad1848->record_pos_read] & 0xff) << 8) | (ad1848->record_buffer[ad1848->record_pos_read] >> 8));
                    dma_channel_write(channel, ((ad1848->record_buffer[ad1848->record_pos_read + 1] & 0xff) << 8) | (ad1848->record_buffer[ad1848->record_pos_read + 1] >> 8));
                } else {
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] >> 8);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read] & 0xff);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read + 1] >> 8);
                    dma_channel_write(channel, ad1848->record_buffer[ad1848->record_pos_read + 1] & 0xff);
                }
                ad1848->record_pos_read += 2;
                ad1848->record_pos_read &= 0xFFFF;
                break;

                /* 0xe0 and 0xf0 reserved */

            default:
                break;
        }

        /* The InterWave's record counter, on a real UltraSound PnP: a count
           of N interrupts with sample N + 1, as the playback counter does,
           and in modes 2 and 3 it is I30/I31 also with one DMA channel. */
        const int iw = (ad1848->type == AD1848_TYPE_INTERWAVE);

        if (iw && !(ad1848->adpcm_pos & 7) && !(ad1848->iw_mode3 && (ad1848->regs[16] & 0x20)))
            ad1848->rec_count--;

        if (ad1848->rec_count < 0) {
            if (fullduplex || (iw && mode2_en))
                ad1848->rec_count = ad1848->regs[31] | (ad1848->regs[30] << 8);
            else
                ad1848->rec_count = ad1848->regs[15] | (ad1848->regs[14] << 8);
            ad1848->adpcm_pos = 0;
            ad1848_count_irq(ad1848, 1);
        }

        if (!iw && !(ad1848->adpcm_pos & 7)) /* ADPCM counts down every 4 bytes */
            ad1848->rec_count--;
    }
}

static void
ad1848_pio_poll(void *priv)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;

    if (ad1848->timer_latch)
        timer_advance_u64(&ad1848->fifo_play_timer, ad1848->timer_latch);
    else
        timer_advance_u64(&ad1848->fifo_play_timer, TIMER_USEC * 1000);

    ad1848_update(ad1848);

    if (ad1848->fifo_enable) {
        if (fifo_get_empty(ad1848->play_fifo)) {
            ad1848->regs[11] |= 0x40;
            ad1848->regs[24] |= 0x01;
        } else {
            ad1848->regs[11] &= 0xbf;
            ad1848->regs[24] &= 0xfe;
        }

        int32_t   temp;
        const int fifo_before = fifo_get_count(ad1848->play_fifo);

        switch (ad1848_play_format(ad1848)) {
            case 0x00: /* Mono, 8-bit PCM */
                if (!fifo_get_empty(ad1848->play_fifo))
                    ad1848->out_l = ad1848->out_r = (int16_t) ((fifo_read(ad1848->play_fifo) ^ 0x80) << 8);
                else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0x10: /* Stereo, 8-bit PCM */
                if (fifo_get_count(ad1848->play_fifo) >= 2) {
                    ad1848->out_l = (int16_t) ((fifo_read(ad1848->play_fifo) ^ 0x80) << 8);
                    ad1848->out_r = (int16_t) ((fifo_read(ad1848->play_fifo) ^ 0x80) << 8);
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0x20: /* Mono, 8-bit Mu-Law */
                if (!fifo_get_empty(ad1848->play_fifo))
                    ad1848->out_l = ad1848->out_r = ad1848_process_mulaw(fifo_read(ad1848->play_fifo));
                else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0x30: /* Stereo, 8-bit Mu-Law */
                if (fifo_get_count(ad1848->play_fifo) >= 2) {
                    ad1848->out_l = ad1848_process_mulaw(fifo_read(ad1848->play_fifo));
                    ad1848->out_r = ad1848_process_mulaw(fifo_read(ad1848->play_fifo));
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0x40: /* Mono, 16-bit PCM little endian */
                if (fifo_get_count(ad1848->play_fifo) >= 2) {
                    temp          = (int32_t) fifo_read(ad1848->play_fifo);
                    ad1848->out_l = ad1848->out_r = (int16_t) ((fifo_read(ad1848->play_fifo) << 8) | temp);
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0x50: /* Stereo, 16-bit PCM little endian */
                if (fifo_get_count(ad1848->play_fifo) >= 4) {
                    temp          = (int32_t) fifo_read(ad1848->play_fifo);
                    ad1848->out_l = (int16_t) ((fifo_read(ad1848->play_fifo) << 8) | temp);
                    temp          = (int32_t) fifo_read(ad1848->play_fifo);
                    ad1848->out_r = (int16_t) ((fifo_read(ad1848->play_fifo) << 8) | temp);
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0x60: /* Mono, 8-bit A-Law */
                if (!fifo_get_empty(ad1848->play_fifo))
                    ad1848->out_l = ad1848->out_r = ad1848_process_alaw(fifo_read(ad1848->play_fifo));
                else
                    ad1848->out_l = ad1848->out_r = 0;

                break;

            case 0x70: /* Stereo, 8-bit A-Law */
                if (fifo_get_count(ad1848->play_fifo) >= 2) {
                    ad1848->out_l = ad1848_process_alaw(fifo_read(ad1848->play_fifo));
                    ad1848->out_r = ad1848_process_alaw(fifo_read(ad1848->play_fifo));
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

                /* 0x80 and 0x90 reserved */

            case 0xa0: /* Mono, 4-bit ADPCM */
                if (!fifo_get_empty(ad1848->play_fifo))
                    ad1848->out_l = ad1848->out_r = ad1848_process_adpcm(ad1848, 0);
                else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0xb0: /* Stereo, 4-bit ADPCM */
                if (fifo_get_count(ad1848->play_fifo) >= 2) {
                    ad1848->out_l = ad1848_process_adpcm(ad1848, 0);
                    ad1848->out_r = ad1848_process_adpcm(ad1848, 1);
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0xc0: /* Mono, 16-bit PCM big endian */
                if (fifo_get_count(ad1848->play_fifo) >= 2) {
                    temp          = (int32_t) fifo_read(ad1848->play_fifo);
                    ad1848->out_l = ad1848->out_r = (int16_t) (fifo_read(ad1848->play_fifo) | (temp << 8));
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

            case 0xd0: /* Stereo, 16-bit PCM big endian */
                if (fifo_get_count(ad1848->play_fifo) >= 4) {
                    temp          = (int32_t) fifo_read(ad1848->play_fifo);
                    ad1848->out_l = (int16_t) (fifo_read(ad1848->play_fifo) | (temp << 8));
                    temp          = (int32_t) fifo_read(ad1848->play_fifo);
                    ad1848->out_r = (int16_t) (fifo_read(ad1848->play_fifo) | (temp << 8));
                } else
                    ad1848->out_l = ad1848->out_r = 0;
                break;

                /* 0xe0 and 0xf0 reserved */

            default:
                break;
        }

        if (ad1848->regs[6] & 0x80)
            ad1848->out_l = 0;
        else
            ad1848->out_l = (int16_t) ((ad1848->out_l * ad1848_vols_7bits[ad1848->regs[6] & ad1848->wave_vol_mask]) >> 16);

        if (ad1848->regs[7] & 0x80)
            ad1848->out_r = 0;
        else
            ad1848->out_r = (int16_t) ((ad1848->out_r * ad1848_vols_7bits[ad1848->regs[7] & ad1848->wave_vol_mask]) >> 16);

        /* PIO playback counts samples and interrupts like DMA playback does. */
        if (fifo_get_count(ad1848->play_fifo) != fifo_before) {
            /* a count of N interrupts after N + 1 samples */
            if (--ad1848->count < 0) {
                ad1848->count = ad1848->regs[15] | (ad1848->regs[14] << 8);
                ad1848_count_irq(ad1848, 0);
            }
        }
    } else {
        ad1848->out_l = ad1848->out_r = 0;
        ad1848->cd_vol_l = ad1848->cd_vol_r = 0;
    }
}

static void
ad1848_poll(void *priv)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;

    if (ad1848->timer_latch)
        timer_advance_u64(&ad1848->timer_count, ad1848->timer_latch);
    else
        timer_advance_u64(&ad1848->timer_count, TIMER_USEC * 1000);

    ad1848_update(ad1848);

    if (ad1848->enable && ad1848_iw_dma_held(ad1848))
        return;

    if (ad1848->enable) {
        int32_t temp;

        switch (ad1848_play_format(ad1848)) {
            case 0x00: /* Mono, 8-bit PCM */
                ad1848->out_l = ad1848->out_r = (int16_t) ((ad1848_dma_channel_read(ad1848, ad1848->dma) ^ 0x80) << 8);
                break;

            case 0x10: /* Stereo, 8-bit PCM */
                ad1848->out_l = (int16_t) ((ad1848_dma_channel_read(ad1848, ad1848->dma) ^ 0x80) << 8);
                ad1848->out_r = (int16_t) ((ad1848_dma_channel_read(ad1848, ad1848->dma) ^ 0x80) << 8);
                break;

            case 0x20: /* Mono, 8-bit Mu-Law */
                ad1848->out_l = ad1848->out_r = ad1848_process_mulaw(ad1848_dma_channel_read(ad1848, ad1848->dma));
                break;

            case 0x30: /* Stereo, 8-bit Mu-Law */
                ad1848->out_l = ad1848_process_mulaw(ad1848_dma_channel_read(ad1848, ad1848->dma));
                ad1848->out_r = ad1848_process_mulaw(ad1848_dma_channel_read(ad1848, ad1848->dma));
                break;

            case 0x40: /* Mono, 16-bit PCM little endian */
                temp          = (int32_t) ad1848_dma_channel_read(ad1848, ad1848->dma);
                ad1848->out_l = ad1848->out_r = (int16_t) ((ad1848_dma_channel_read(ad1848, ad1848->dma) << 8) | temp);
                break;

            case 0x50: /* Stereo, 16-bit PCM little endian */
                temp          = (int32_t) ad1848_dma_channel_read(ad1848, ad1848->dma);
                ad1848->out_l = (int16_t) ((ad1848_dma_channel_read(ad1848, ad1848->dma) << 8) | temp);
                temp          = (int32_t) ad1848_dma_channel_read(ad1848, ad1848->dma);
                ad1848->out_r = (int16_t) ((ad1848_dma_channel_read(ad1848, ad1848->dma) << 8) | temp);
                break;

            case 0x60: /* Mono, 8-bit A-Law */
                ad1848->out_l = ad1848->out_r = ad1848_process_alaw(ad1848_dma_channel_read(ad1848, ad1848->dma));
                break;

            case 0x70: /* Stereo, 8-bit A-Law */
                ad1848->out_l = ad1848_process_alaw(ad1848_dma_channel_read(ad1848, ad1848->dma));
                ad1848->out_r = ad1848_process_alaw(ad1848_dma_channel_read(ad1848, ad1848->dma));
                break;

                /* 0x80 and 0x90 reserved */

            case 0xa0: /* Mono, 4-bit ADPCM */
                ad1848->out_l = ad1848->out_r = ad1848_process_adpcm(ad1848, 0);
                break;

            case 0xb0: /* Stereo, 4-bit ADPCM */
                ad1848->out_l = ad1848_process_adpcm(ad1848, 0);
                ad1848->out_r = ad1848_process_adpcm(ad1848, 1);
                break;

            case 0xc0: /* Mono, 16-bit PCM big endian */
                temp          = (int32_t) ad1848_dma_channel_read(ad1848, ad1848->dma);
                ad1848->out_l = ad1848->out_r = (int16_t) (ad1848_dma_channel_read(ad1848, ad1848->dma) | (temp << 8));
                break;

            case 0xd0: /* Stereo, 16-bit PCM big endian */
                temp          = (int32_t) ad1848_dma_channel_read(ad1848, ad1848->dma);
                ad1848->out_l = (int16_t) (ad1848_dma_channel_read(ad1848, ad1848->dma) | (temp << 8));
                temp          = (int32_t) ad1848_dma_channel_read(ad1848, ad1848->dma);
                ad1848->out_r = (int16_t) (ad1848_dma_channel_read(ad1848, ad1848->dma) | (temp << 8));
                break;

                /* 0xe0 and 0xf0 reserved */

            default:
                break;
        }

        if (ad1848->regs[6] & 0x80)
            ad1848->out_l = 0;
        else
            ad1848->out_l = (int16_t) ((ad1848->out_l * ad1848_vols_7bits[ad1848->regs[6] & ad1848->wave_vol_mask]) >> 16);

        if (ad1848->regs[7] & 0x80)
            ad1848->out_r = 0;
        else
            ad1848->out_r = (int16_t) ((ad1848->out_r * ad1848_vols_7bits[ad1848->regs[7] & ad1848->wave_vol_mask]) >> 16);

        if (!(ad1848->adpcm_pos & 7)) { /* ADPCM counts down every 4 bytes */
            if (ad1848->type != AD1848_TYPE_INTERWAVE || !ad1848->iw_mode3 || (ad1848->iw_mode3 && !(ad1848->regs[16] & 0x10)))
                ad1848->count--;
        }

        if (ad1848->count < 0) {
            ad1848->count     = ad1848->regs[15] | (ad1848->regs[14] << 8);
            ad1848->adpcm_pos = 0;
            ad1848_count_irq(ad1848, 0);
        }
    } else {
        ad1848->out_l = ad1848->out_r = 0;
        ad1848->cd_vol_l = ad1848->cd_vol_r = 0;
    }
}

void
cs4231a_irq_poll(void *priv)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;

    timer_advance_u64(&ad1848->cs4231a_irq_timer, (ad1848_timer_unit(ad1848) * TIMER_USEC));
    ad1848->irq_timer_count--;

    if (ad1848->irq_timer_count < 0) {
        ad1848_log("Firing timer IRQ\n");
        /* the InterWave's interrupt enable (I10 bit 1) gates the line */
        ad1848_irq(ad1848, (ad1848->type != AD1848_TYPE_INTERWAVE) || (ad1848->regs[10] & 0x02));
        ad1848_log("Setting timer interrupt bit in I24\n");
        ad1848->regs[24] |= 0x40;
        ad1848_log("Setting global interrupt bit in Status\n");
        ad1848->status |= 0x01;
        ad1848->irq_timer_count = (ad1848->regs[21] << 8) + ad1848->regs[20];
    }
}

void
ad1848_set_cd_audio_channel(void *priv, int channel)
{
    ad1848_t *ad1848 = (ad1848_t *) priv;

    const int max_channel = (ad1848->type >= AD1848_TYPE_CS4231) ? 31 : (ad1848->type == AD1848_TYPE_OPTI930) ? 19 : 15;
    if (channel > max_channel)
        channel = max_channel;

    ad1848->cd_vol_reg = channel;
}

void
ad1848_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const ad1848_t *ad1848 = (ad1848_t *) priv;
    double          c;
    double          volume = channel ? ad1848->cd_vol_r : ad1848->cd_vol_l;

    c       = ((*buffer) * volume) / 65536.0;
    *buffer = c;
}

/* An analog input's gain into the output mix (I2/I3, I4/I5, or the CS4231's
   and OPTi 930's line I18/I19), at CD audio's scale: 1.0 is 0 dB, 0 when
   muted or when the chip lacks that input. */
void
ad1848_get_input_gain(const ad1848_t *ad1848, int channel, double *l, double *r)
{
    *l = *r = 0.0;

    if ((channel != AD1848_AUX1) && (channel != AD1848_AUX2) && (channel != AD1848_LINE_IN))
        return;
    if ((channel == AD1848_LINE_IN) && (ad1848->type < AD1848_TYPE_CS4231) && (ad1848->type != AD1848_TYPE_OPTI930))
        return;

    if (!(ad1848->regs[channel] & 0x80))
        *l = ad1848_vols_5bits_aux_gain[ad1848->regs[channel] & 0x1f] / 65536.0;
    if (!(ad1848->regs[channel + 1] & 0x80))
        *r = ad1848_vols_5bits_aux_gain[ad1848->regs[channel + 1] & 0x1f] / 65536.0;
}

/* The line in through the input the board wires it to (line_reg), for the
   boards' line monitor callbacks. */
void
ad1848_line_gain(void *priv, double *l, double *r)
{
    const ad1848_t *ad1848 = (const ad1848_t *) priv;

    ad1848_get_input_gain(ad1848, ad1848->line_reg, l, r);
}

/* Sets the FM volume of a Crystal chip from its other register set (the
   SBPro mixer): as a write to I18/I19, the LINE input the external FM comes
   in on (DAC2 on the CS4235), or with internal FM to X6/X7. channel: 0 = left,
   1 = right. */
void
ad1848_set_fm_volume(ad1848_t *ad1848, int channel, uint8_t val, int internal)
{
    int vol;

    if (ad1848->type == AD1848_TYPE_CS4235) {
        ad1848->regs[18 | channel] = val;
        ad1848_cs4235_fm_volume(ad1848);
        return;
    }

    if (internal) {
        ad1848->xregs[6 | channel] = val;
        vol                        = (val & 0x80) ? 0 : ad1848_vols_7bits[val & 0x3f];
    } else {
        ad1848->regs[18 | channel] = val;
        vol                        = (val & 0x80) ? 0 : (int) ad1848_vols_5bits_aux_gain[val & 0x1f];
    }

    if (channel)
        ad1848->fm_vol_r = vol;
    else
        ad1848->fm_vol_l = vol;
}

void
ad1848_filter_channel(void *priv, int channel, double *out_l, double *out_r)
{
    const ad1848_t *ad1848 = (ad1848_t *) priv;

    const int max_channel = (ad1848->type >= AD1848_TYPE_CS4231) ? 31 : (ad1848->type == AD1848_TYPE_OPTI930) ? 19 : 15;
    if (channel > max_channel)
        channel = max_channel;

    if (ad1848->regs[channel] & 0x80) {
        *out_l = 0.0;
    } else {
        *out_l = ((*out_l) * ad1848_vols_5bits_aux_gain[ad1848->regs[channel] & 0x1f]) / 65536.0;
    }

    if (ad1848->regs[channel + 1] & 0x80) {
        *out_r = 0.0;
    } else {
        *out_r = ((*out_r) * ad1848_vols_5bits_aux_gain[ad1848->regs[channel + 1] & 0x1f]) / 65536.0;
    }
}

static void
ad1848_record_aa_design(ad1848_t *ad1848, int out_rate, int in_rate)
{
    const double fc    = (0.9 * 0.5) * ((double) out_rate);
    const double w0    = (2.0 * M_PI * fc) / ((double) in_rate);
    const double cw    = cos(w0);
    const double sw    = sin(w0);
    const double alpha = sw / (2.0 * 0.70710678118654752);
    const double a0    = 1.0 + alpha;

    ad1848->record_aa_b0_mic = ((1.0 - cw) / 2.0) / a0;
    ad1848->record_aa_b1_mic = (1.0 - cw) / a0;
    ad1848->record_aa_b2_mic = ad1848->record_aa_b0_mic;
    ad1848->record_aa_a1_mic = (-2.0 * cw) / a0;
    ad1848->record_aa_a2_mic = (1.0 - alpha) / a0;
}

static double
ad1848_record_aa_step(ad1848_t *ad1848, int ch, double x)
{
    const double y = (ad1848->record_aa_b0_mic * x) + ad1848->record_aa_z1_mic[ch];

    ad1848->record_aa_z1_mic[ch] = (ad1848->record_aa_b1_mic * x) - (ad1848->record_aa_a1_mic * y)
                                + ad1848->record_aa_z2_mic[ch];
    ad1848->record_aa_z2_mic[ch] = (ad1848->record_aa_b2_mic * x) - (ad1848->record_aa_a2_mic * y);

    return y;
}

/* LMGE/RMGE (I0/I1 bit 5) give the microphone 20 dB. The CS4236B and later
   have them in MODES 1 and 2 only; the InterWave's bit is a plain read/write one. */
int
ad1848_mic_boost(const ad1848_t *ad1848, int channel)
{
    if (ad1848->type == AD1848_TYPE_INTERWAVE)
        return 1;
    if ((ad1848->type >= AD1848_TYPE_CS4236B) && ((ad1848->regs[12] & 0x60) == 0x60))
        return 1;
    return (ad1848->regs[channel ? 1 : 0] & 0x20) ? 10 : 1;
}

/* WSS ADC input handling shared by board frontends. Uses the CS423x
 * capture resampler and anti-alias filter, without requiring an SBPro DSP. */
void
ad1848_capture_split(ad1848_t *ad1848, const int16_t *host, const int16_t *line,
                     int frames, int input_rate)
{
    int rate = ad1848->rec_freq > 0 ? ad1848->rec_freq : ad1848->freq;
    if (rate <= 0 || input_rate <= 0 || frames <= 0)
        return;
    if (input_rate != ad1848->record_denom_mic || rate != ad1848->record_rate_mic) {
        ad1848->record_denom_mic = input_rate;
        ad1848->record_rate_mic = rate;
        ad1848->record_phase_mic = 0;
        ad1848->record_prev_valid_mic = 0;
        memset(ad1848->record_aa_z1_mic, 0, sizeof(ad1848->record_aa_z1_mic));
        memset(ad1848->record_aa_z2_mic, 0, sizeof(ad1848->record_aa_z2_mic));
        ad1848->record_aa_active_mic = rate < input_rate;
        if (ad1848->record_aa_active_mic)
            ad1848_record_aa_design(ad1848, rate, input_rate);
    }
    double gain[2] = {
        pow(10.0, 1.5 * (ad1848->regs[0] & 15) / 20.0),
        pow(10.0, 1.5 * (ad1848->regs[1] & 15) / 20.0)
    };
    for (int frame = 0; frame < frames; frame++) {
        int32_t in[2];
        int32_t mic = host ? ((int32_t) host[2*frame] + host[2*frame+1]) / 2 : 0;
        for (unsigned ch = 0; ch < 2; ch++) {
            unsigned sel = ad1848->regs[ch] & 0xc0;
            double value = sel == 0x80 ? mic * ad1848_mic_boost(ad1848, ch) : (sel == 0 && line ? line[2*frame+ch] : 0);
            if (ad1848->record_aa_active_mic)
                value = ad1848_record_aa_step(ad1848, ch, value);
            value *= gain[ch];
            in[ch] = value < -32768 ? -32768 : value > 32767 ? 32767 : (int32_t) value;
        }
        if (!ad1848->record_prev_valid_mic) {
            ad1848->record_prev_l_mic = in[0];
            ad1848->record_prev_r_mic = in[1];
            ad1848->record_prev_valid_mic = 1;
        }
        ad1848->record_phase_mic += rate;
        while (ad1848->record_phase_mic >= input_rate) {
            ad1848->record_phase_mic -= input_rate;
            int64_t num = rate - ad1848->record_phase_mic;
            int32_t l = ad1848->record_prev_l_mic +
                (in[0] - ad1848->record_prev_l_mic) * num / rate;
            int32_t r = ad1848->record_prev_r_mic +
                (in[1] - ad1848->record_prev_r_mic) * num / rate;
            unsigned pos = ad1848->record_pos_write_mic;
            ad1848->record_buffer[pos] = l;
            ad1848->record_buffer[(pos + 1) & 0xffff] = r;
            ad1848->record_pos_write_mic = (pos + 2) & 0xffff;
        }
        ad1848->record_prev_l_mic = in[0];
        ad1848->record_prev_r_mic = in[1];
    }
}

void
ad1848_init(ad1848_t *ad1848, uint8_t type)
{
    uint8_t c;
    double  attenuation;

    ad1848_log("AD1848: init(%02X)\n", type);

    /* the type first: the rate set below chooses the output filter by it */
    ad1848->type   = type;
    ad1848->status = 0xcc;
    ad1848->index = ad1848->trd = 0;
    ad1848->mce                 = 0x40;
    ad1848->wten                = 0;

    ad1848->regs[0] = ad1848->regs[1] = 0;
    ad1848->regs[2] = ad1848->regs[3] = 0x80; /* Line-in */
    ad1848->regs[4] = ad1848->regs[5] = 0x80;
    ad1848->regs[6] = ad1848->regs[7] = 0x80; /* Left/right Output */
    ad1848->regs[8]                   = 0;
    ad1848->regs[9]                   = 0x08;
    ad1848->regs[10] = ad1848->regs[11] = 0;
    ad1848->regs[12] = (type >= AD1848_TYPE_CS4248) ? 0x8a : 0xa;
    ad1848->regs[13] = 0;
    ad1848->regs[14] = ad1848->regs[15] = 0;

    if (type == AD1848_TYPE_OPTI930) {
        ad1848->regs[18] = ad1848->regs[19] = 0x88; /* LINE volume */
        ad1848->regs[20] = ad1848->regs[21] = 0x84; /* OPTi 930 MIC volume */
        ad1848->regs[22] = ad1848->regs[23] = 0x84; /* OPTi 930 master volume */
        ad1848->regs[24]                    = 0;
        ad1848->regs[25]                    = 0;
    } else if (type == AD1848_TYPE_CS4231) {
        ad1848->regs[16] = ad1848->regs[17] = 0;
        ad1848->regs[18] = ad1848->regs[19] = 0x88;
        ad1848->regs[22]                    = 0x80;
        ad1848->regs[24]                    = 0;
        ad1848->regs[25]                    = CS4231;
        ad1848->regs[26]                    = 0x80;
        ad1848->regs[29]                    = 0x80;
    } else if (type >= AD1848_TYPE_CS4232) {
        ad1848->regs[16] = ad1848->regs[17] = 0;
        if (type == AD1848_TYPE_CS4235)
            ad1848->regs[18] = ad1848->regs[19] = 0x07; /* DAC2 volume: +1.5 dB, not muted */
        else
            ad1848->regs[18] = ad1848->regs[19] = 0x88; /* LINE volume: 0 dB, muted */
        ad1848->regs[20] = ad1848->regs[21] = 0;
        ad1848->regs[22] = ad1848->regs[23] = 0;
        ad1848->regs[24]                    = 0;
        ad1848->regs[25]                    = (type == AD1848_TYPE_CS4232) ? CS4232 : CS4236;
        ad1848->regs[26]                    = 0xa0;
        ad1848->regs[27] = ad1848->regs[29] = 0;
        ad1848->regs[30] = ad1848->regs[31] = 0;

        if (type >= AD1848_TYPE_CS4236B) {
            if (type < AD1848_TYPE_CS4235)
                ad1848->xregs[0] = ad1848->xregs[1] = 0xe8;
            ad1848->xregs[2] = ad1848->xregs[3] = 0xcf;
            ad1848->xregs[4]                    = 0x84;
            ad1848->xregs[5]                    = 0;
            ad1848->xregs[6] = ad1848->xregs[7] = 0x80;
            ad1848->xregs[8] = ad1848->xregs[9] = 0;
            ad1848->xregs[10]                   = 0x3f;
            ad1848->xregs[11]                   = 0xc0;
            ad1848->xregs[14] = ad1848->xregs[15] = 0;
            ad1848->xregs[16] = ad1848->xregs[17] = 0;
        }
    }

    ad1848_updatefreq(ad1848);

    ad1848->out_l = ad1848->out_r = 0;
    ad1848->fm_vol_l = ad1848->fm_vol_r = 65536;
    ad1848->cd_vol_l = ad1848->cd_vol_r = 65536;
    ad1848->cd_vol_reg = -1;
    ad1848_updatevolmask(ad1848);
    if (type >= AD1848_TYPE_CS4235)
        ad1848->fmt_mask = 0x50;
    else
        ad1848->fmt_mask = 0x70;

    for (c = 0; c < 128; c++) {
        attenuation = 0.0;
        if (c & 0x40) {
            if (c < 72)
                attenuation = (c - 72) * -1.5;
        } else {
            if (c & 0x01)
                attenuation -= 1.5;
            if (c & 0x02)
                attenuation -= 3.0;
            if (c & 0x04)
                attenuation -= 6.0;
            if (c & 0x08)
                attenuation -= 12.0;
            if (c & 0x10)
                attenuation -= 24.0;
            if (c & 0x20)
                attenuation -= 48.0;
        }

        /* dB of amplitude: 1.5 dB per code (AD1848K, CS4231A and CS4236B data sheets) */
        attenuation = pow(10, attenuation / 20);

        ad1848_vols_7bits[c] = (int) (attenuation * 65536);
    }

    for (c = 0; c < 32; c++) {
        attenuation = 12.0;
        if (c & 0x01)
            attenuation -= 1.5;
        if (c & 0x02)
            attenuation -= 3.0;
        if (c & 0x04)
            attenuation -= 6.0;
        if (c & 0x08)
            attenuation -= 12.0;
        if (c & 0x10)
            attenuation -= 24.0;

        /* dB of amplitude: +12 to -34.5 dB in 1.5 dB steps */
        attenuation = pow(10, attenuation / 20);

        ad1848_vols_5bits_aux_gain[c] = (attenuation * 65536);
    }

    /* the ADC's gain: 0 to +22.5 dB in 1.5 dB steps */
    for (c = 0; c < 16; c++)
        ad1848_adc_gain[c] = pow(10.0, (1.5 * (double) c) / 20.0);

    timer_add(&ad1848->timer_count, ad1848_poll, ad1848, 0);
    timer_add(&ad1848->rec_timer_count, ad1848_input_poll, ad1848, 0);

    ad1848->play_fifo = (void *) fifo16_init();
    timer_add(&ad1848->fifo_play_timer, ad1848_pio_poll, ad1848, 0);

    if ((ad1848->type != AD1848_TYPE_DEFAULT) && (ad1848->type != AD1848_TYPE_CS4248))
        sound_set_cd_audio_filter(ad1848_filter_cd_audio, ad1848);

    if ((ad1848->type >= AD1848_TYPE_CS4231) && (ad1848->type < AD1848_TYPE_CS4235))
        timer_add(&ad1848->cs4231a_irq_timer, cs4231a_irq_poll, ad1848, 0);
}
