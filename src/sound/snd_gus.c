/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Gravis UltraSound emulation.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          win2kgamer
 *          mr b0nk 500, <b0nk@b0nk.xyz>
 *          Andreas Zdziarstek (https://github.com/gmcn42)
 *
 *          Copyright 2010-2020 Sarah Walker.
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright      2026 win2kgamer
 *          Copyright      2026 mr b0nk 500
 *          Copyright      2026 Andreas Zdziarstek
 */


#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <math.h>

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/io.h>
#include <86box/midi.h>
#include <86box/nmi.h>
#include <86box/gameport.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/sound.h>
#include "cpu.h"
#include <86box/snd_ad1848.h>
#include <86box/snd_sb.h>
#include <86box/snd_sb_dsp.h>
#include <86box/plat_fallthrough.h>
#include <86box/plat_unused.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/log.h>
#include <86box/isapnp.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/i2c.h>
#include <86box/filters.h>
#include <86box/snd_resample.h>

#define GUS_PNP_ROM   "roms/sound/gravis/OLDGRAV.ROM" /* Gravis UltraSound PnP ROM, old with MPU401 IRQ */
#define GUS_PNP_ROM_N "roms/sound/gravis/GRAVIS.ROM" /* Gravis UltraSound PnP ROM, new with no MPU401 IRQ */
#define GUS_PNP_NOCD  "roms/sound/gravis/GRAVNOCD.ROM" /* Gravis UltraSound PnP ROM, ATAPI CD-ROM disabled */
#define GUS_COMPAQ_N  "roms/sound/gravis/COMPNEW.ROM" /* Compaq/STB UltraSound 32 ROM */
#define IW_SAMPLE_ROM "roms/sound/gravis/IWROM.BIN" /* 1MB InterWave sample ROM */

/* Corners of the TEA6330T's bass and treble shelves (the frequency where the
   gain is half the shelf's, in dB), from the curves in its data sheet (fig. 6
   and 7). They follow from the capacitors at the chip: the board's are assumed
   to be those of the data sheet's circuit. */
#define TEA6330T_BASS_HZ       260.0
#define TEA6330T_TREBLE_HZ     5000.0

#define GUS_REC_SAFEFTY_MARGIN 4096
#define GUS_REC_MAX_MARGIN (GUS_REC_SAFEFTY_MARGIN * 2)

#ifdef ENABLE_GUS_LOG
int gus_do_log = ENABLE_GUS_LOG;

static void
gus_log(void *priv, const char *fmt, ...)
{
    if (gus_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define gus_log(fmt, ...)
#endif

enum {
    MIDI_INT_RECEIVE  = 0x01,
    MIDI_INT_TRANSMIT = 0x02,
    MIDI_INT_OVERRUN  = 0x20,
    MIDI_INT_MASTER   = 0x80
};

enum {
    MIDI_CTRL_TRANSMIT_MASK = 0x60,
    MIDI_CTRL_TRANSMIT      = 0x20,
    MIDI_CTRL_RECEIVE       = 0x80
};

enum {
    GUS_INT_MIDI_TRANSMIT = 0x01,
    GUS_INT_MIDI_RECEIVE  = 0x02
};

enum {
    GUS_TIMER_CTRL_AUTO = 0x01
};

enum {
    GUS_CLASSIC    = 0,
    GUS_CLASSIC_34 = 1,
    GUS_CLASSIC_37 = 2,
    GUS_MAX        = 3,
    GUS_ACE        = 4,
    GUS_VIPERMAX   = 5,
    GUS_EXTREME    = 6,
    GUS_INTERWAVE  = 7
};

enum {
    IW_GUS_PNP_OLD  = 0,
    IW_GUS_PNP_NEW  = 1,
    IW_GUS_PNP_NOCD = 2,
    IW_GUS_COMPAQ   = 3
};

enum {
    GUS_ICS2101_MIC_IN  = 0,
    GUS_ICS2101_LINE_IN = 1,
    GUS_ICS2101_CD_IN   = 2,
    GUS_ICS2101_GF1_OUT = 3,
    GUS_ICS2101_UNUSED  = 4,
    GUS_ICS2101_MASTER  = 5,
    GUS_ICS2101_MAX     = 6
};

typedef struct ics2101_chan_t {
    uint8_t ctrl[2];
    double level[2];
    uint8_t pan;
} ics2101_chan_t;

typedef struct ics2101_t {
    uint8_t        addr;
    ics2101_chan_t channels[GUS_ICS2101_MAX];
} ics2101_t;

typedef struct gus_t {
    int reset;

    void       *src_snd;
    void       *src_codec; /* the GUS MAX, InterWave and daughter card codec */
    void       *line_mon; /* the mixer playing the line in */
    const int  *clock;

    int      global;
    uint32_t addr;
    uint32_t dmaaddr;
    int      voice;
    uint64_t start[32];
    uint64_t end[32];
    uint64_t cur[32];
    uint64_t startx[32];
    uint64_t endx[32];
    uint64_t curx[32];
    int      rstart[32];
    int      rend[32];
    int      rcur[32];
    uint16_t freq[32];
    uint16_t rfreq[32];
    uint8_t  rrate[32]; /* the ramp rate register as written */
    uint32_t frame;     /* the GF1's frame counter */
    uint8_t  ctrl[32];
    uint8_t  rctrl[32];
    int      pan_r[32];
    int      t1on;
    int      t2on;
    uint8_t  tctrl;
    uint16_t t1;
    uint16_t t2;
    uint16_t t1l;
    uint16_t t2l;
    uint8_t  irqstatus;
    uint8_t  irqstatus2;
    uint8_t  adcommand;
    int      waveirqs[32];
    int      rampirqs[32];
    int      voices;
    uint8_t  dmactrl;

    int32_t out_l;
    int32_t out_r;

    /* The GF1's voices at rest and what each adds to a frame (gus_gf1_frame()),
       and the frame of the voices in still_all when all of them are at rest. */
    uint32_t still;
    int32_t  still_l[32];
    int32_t  still_r[32];
    uint32_t still_all;
    int32_t  still_all_l;
    int32_t  still_all_r;
    uint32_t still_wave_end; /* the voices at rest whose next step would pass their end */
    uint32_t still_ramp_end;
    uint32_t still_irq; /* the voices at rest that have an IRQ enabled */
    uint32_t rest_of;   /* the voices at rest that rest_l and rest_r are the sum of */
    int32_t  rest_l;
    int32_t  rest_r;

    /* The chip's voice IRQ (gus_voice_irq()): the kinds it holds, the
       voice, and the kinds acknowledged at 8Fh that the chip has not carried
       out yet. */
    uint8_t irq_wave;
    uint8_t irq_ramp;
    uint8_t irq_voice;
    uint8_t irq_wave_ack;
    uint8_t irq_ramp_ack;
    uint8_t irq_ack_voice; /* the voice a pending acknowledge is for */

    int16_t buffer[2][SOUNDBUFLEN];
    int     pos;

    pc_timer_t samp_timer;
    uint64_t   samp_latch;
    uint64_t   frame_latch; /* period of the frame that is being played */

    /* The frames on their way to the source (gus_update()): those that are
       not taken yet, and the last ones that were, for the conversion to the
       source's rate. */
#define GUS_FRAME_FIFO 64
    struct {
        float    l;
        float    r;
        uint64_t latch;
    } frame_fifo[GUS_FRAME_FIFO];
    uint32_t frame_wr;
    uint32_t frame_rd;
    float    frame_hist[2][2 * SOUND_RESAMPLE_TAPS]; /* per side, each written twice */
    uint64_t frame_hist_latch[2 * SOUND_RESAMPLE_TAPS];
    int      frame_hpos;
    int      frame_same;  /* consecutive frames like the one before them */
    double   frame_phase; /* where the source is between two frames */

    /* The output of the cards with a GF1 (gus_out_get()): what the steps
       between the DAC's words add to the source's next samples, the steps
       that have settled by each of them, the level of the settled ones, the
       word that stands now and the time to the next one. */
#define GUS_OUT_LEN 56 /* source samples until a step has settled */
    float  out_add[2][2 * GUS_OUT_LEN];
    float  out_settle[2][2 * GUS_OUT_LEN];
    int    out_at;
    int    out_live; /* source samples until the last step has settled */
    double out_base[2];
    float  out_word[2];
    double out_next;

    /* Its low-cut: the last input and output per side. */
    double lowcut_in[2];
    double lowcut_out[2];
    double lowcut_keep;

    /* What gus_update() keeps between calls: the source's rate and the timer's
       unit, one source sample in timer units, and in out_ratio the frame of
       out_latch timer units in source samples. */
    double   src_rate;
    uint64_t src_usec;
    uint64_t src_latch;
    uint64_t out_latch;
    double   out_ratio;

    int dac_direct; /* the source gets the DAC's words as they are (the unit test reads them) */

    uint8_t *ram;
    uint8_t *rom;
    uint32_t gus_end_ram;
    uint32_t gus_end_rom;

    int irqnext;

    uint8_t irq_state;
    uint8_t midi_irq_state;

    pc_timer_t timer_1;
    pc_timer_t timer_2;

    uint8_t  type;

    int      irq;
    int      irq2;
    int      dma;
    int      irq_midi;
    int      dma2;
    uint16_t base;
    int      latch_enable;

    uint8_t  irq_ctrl;
    uint8_t  dma_ctrl;

    uint8_t sb_2xa;
    uint8_t sb_2xc;
    uint8_t sb_2xc_toggle;
    uint8_t sb_2xe;
    uint8_t sb_ctrl;
    int     sb_nmi;

    uint8_t joy_trim;
    uint8_t reg_ctrl;
    uint8_t jumper;

    uint8_t ad_status;
    uint8_t ad_data;
    uint8_t ad_timer_ctrl;

    midi_tx_t midi_tx;
    uint8_t midi_ctrl;
    uint8_t midi_status;
    uint8_t midi_queue[64];
    uint8_t   midi_shift; /* the byte on the wire */
    uint8_t   midi_hold;  /* the byte that waits behind it */
    int       midi_held;
    uint8_t   midi_rx;       /* the receive register */
    uint8_t   midi_loop[15]; /* looped bytes in front of it (InterWave) */
    int       midi_loop_used;
    uint8_t midi_data;
    int     midi_r;
    int     midi_w;
    int     midi_used;
    int     uart_in;
    int     uart_out;
    int     sysex;

    uint8_t  gp1_in;
    uint8_t  gp1_out;
    uint8_t  gp2_in;
    uint8_t  gp2_out;
    uint16_t gp1_addr;
    uint16_t gp2_addr;
    uint16_t cur_gp1;
    uint16_t cur_gp2;

    uint8_t usrr;

    void   *gameport;

    uint8_t max_ctrl;
    uint8_t daughter; /* 16-bit recording daughter card (CS4231) fitted */

    ad1848_t ad1848;

    ics2101_t ics2101;

    sb_t    *ess; /* GUS Extreme ES1688 */
    uint16_t gus_new_base;
    uint8_t  gus_reloc_latch;
    uint8_t  gus_reloc_state;

    uint16_t cur_codec_addr;
    uint8_t  dmaover;

    /* GUS ADC */
    uint8_t    adc_srate;
    uint8_t    adc_ctrl;
    uint16_t   adc_freq;
    uint8_t    adc_irq;
    double     inputlatch;
    pc_timer_t sample_timer;
    uint8_t    rec_dma_ff;
    uint16_t   rec_dma_data;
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

    /* The InterWave's synthesizer on its codec's AUX1 input, for the ADC. */
#define GUS_AUX1_TAPS 512    /* the longest filter: a record rate a tenth of the frame rate */
    uint64_t aux1_rec_latch; /* the record and frame periods the filter is for */
    uint64_t aux1_frame_latch;
    int      aux1_kept; /* the words are kept: the codec records */
    int      aux1_taps; /* 0: the ADC gets the words as they are */
    int      aux1_pos;
    float    aux1_hist[2][2 * GUS_AUX1_TAPS]; /* per side, each word written twice */
    float    aux1_fir[(SOUND_RESAMPLE_STEPS + 1) * GUS_AUX1_TAPS];
    int16_t record_buffer[0x10000];

    /* GUS PnP */
    void     *pnp_card;
    isapnp_device_config_t *gus_pnp_config;
    int      pnp;
    uint8_t  pnp_rom[512];
    uint16_t cur_p2xr_addr;
    uint16_t cur_p3xr_addr;
    uint8_t  cur_irq1;
    uint8_t  cur_irq2;
    uint8_t  cur_dma1;
    uint8_t  cur_dma2;
    uint16_t cur_adlib_addr;
    uint8_t  cur_sb_irq;
    uint8_t  cur_sb_dma;
    uint16_t cur_mpu_addr;
    uint8_t  cur_mpu_irq;
    uint8_t  lmc_ctrl;
    uint16_t lmc_il_ctrl;
    uint16_t lmc_il_base;
    uint8_t  compat;
    uint8_t  dec_ctrl;
    uint8_t  iveri;
    uint8_t  mpu401a;
    uint8_t  mpu401b;
    uint8_t  emuirq;
    uint8_t  voice_autoinc;
    uint8_t  data_lo; /* the byte written to 3X4, until 3X5 is written */
    uint8_t  synth_global;
    uint8_t  iw_enhanced;
    uint8_t  iw_rev;
    uint16_t lfo_base;
    uint8_t  synth_upper[32];
    uint8_t  lfo_freq[32];
    uint8_t  lfo_vol[32];
    uint16_t r_offset[32];
    uint16_t r_offset_final[32];
    uint16_t l_offset[32];
    uint16_t l_offset_final[32];
    uint16_t effects_vol[32];
    uint16_t effects_vol_final[32];
    uint8_t  effects_accum[32];
    uint8_t  synth_mode[32];
    uint8_t  cur_half[32];        /* the tenth bit of the address fraction (gus_iw_inc()) */
    uint8_t  synth_upper_set[32]; /* what the enhanced mode wrote to 10h */
    uint8_t  lmc_dma_high;
    uint16_t lmc_dma_conf;
    uint8_t  gus_avoice;
    uint64_t effects_addr[32];
    int32_t  effects_sum[8]; /* the effects accumulators */

    /* InterWave LFO processing */
    uint8_t  lfo_cur_voice       : 5;
    uint8_t  lfo_cur_mode        : 1;
    uint8_t  lfo_cur_ramp_voice  : 5;
    uint8_t  lfo_cur_ramp_mode   : 1;

    /* InterWave memory banking: what each bank holds, and where each
       256 KB of the address range lies in ram */
    uint32_t iw_bank_mask[4];
    uint32_t iw_map_base[64];
    uint32_t iw_map_mask[64];

    /* CD-ROM enable */
    uint8_t  iw_atapi;

    /* TEA6330T */
    uint16_t cur_tea6330_addr;
    void    *i2c;
    void    *tea6330t;
    uint8_t  tea6330t_data[8];
    uint8_t  tval;
    uint8_t  bval;
    double   tea6330t_bass[16]; /* shelf gains in dB per code */
    double   tea6330t_treble[16];

    void *   log; /* New logging system */
} gus_t;

static int gus_gf1_irqs[8]  = { -1, 2, 5, 3, 7, 11, 12, 15 };
static int gus_midi_irqs[8] = { -1, 2, 5, 3, 7, 11, 12, 15 };
static int gus_dmas[8]      = { -1, 1, 3, 5, 6, 7, -1, -1 };

/* A DMA channel by its code in the DMA control register. The InterWave has
   DMA 0 as code 6 (the programmer's guide, "UDCI"). */
static int
gus_dma_of(const gus_t *gus, const uint8_t code)
{
    if ((gus->type == GUS_INTERWAVE) && ((code & 7) == 6))
        return 0;

    return gus_dmas[code & 7];
}

/* The GF1 mixes at a rate that drops with the number of active voices (the
   InterWave's enhanced mode stays at 44.1 kHz). Its source does not follow:
   it stays at 44.1 kHz, the rate at up to 14 voices, and gus_update() brings
   the frames to it. Software that changes the voice count all the time
   (Impulse Tracker does, several times a second) would otherwise make the
   host start a new stream at every change, and changes that follow each other
   within a few blocks left gaps in the sound. */
static void
gus_update_samp_rate(gus_t *gus)
{
    double rate = 44100.0;

    if ((gus->voices >= 14) && (gus->type == GUS_INTERWAVE) && !gus->iw_enhanced) {
        /* The InterWave's GF1 mode: a frame is 27.5 periods of its 16.9344
           MHz crystal for every voice, less one, in whole periods. On a
           real UltraSound PnP: 384.00 periods at 14 voices, 686.06 at 25,
           714.10 at 26, 879.05 at 32, and so for all 19 counts; a GF1 has
           16 periods of 9.8784 MHz a voice, which would be 685.71, 713.14
           and 877.71. */
        rate = 16934400.0 / floor((27.5 * gus->voices) - 1.0);
    } else if (gus->type != GUS_INTERWAVE) {
        /* The GF1: 16 periods of its 9.8784 MHz clock for every voice, also
           below the 14 the manuals give as the least: a real UltraSound
           (board 3.7) has 22.69 us a frame at 14 voices, 9.74 us at six and
           4.92 us at three. With one voice the frame is that of three and
           with two that of four (4.91 and 6.55 us). */
        const int slots = (gus->voices < 3) ? (gus->voices + 2) : gus->voices;

        rate = 9878400.0 / (16.0 * (double) slots);
    }

    gus->samp_latch = (uint64_t) (TIMER_USEC * (1000000.0 / rate));
    sound_source_set_rate(gus->src_snd, 44100.0);
}

double ics2101_att[128];

double ics2101_pan[] = { 0.35481, 0.35481, 0.35481, 0.37584, 0.47315, 0.53088, 0.59566, 0.66834,
                         0.70795,
                         0.74989, 0.79433, 0.84140, 0.89125, 0.94406, 1.00000, 1.00000, 1.00000 };

static double iw_vols_5bits_master_gain[32];
static double iw_input_gain_vols_4bits[16];

void    gus_write(uint16_t addr, uint8_t val, void *priv);
uint8_t gus_read(uint16_t addr, void *priv);

/* The sizes of the InterWave's four memory banks, in units of 256 KB, for
   the sixteen values of its DRAM configuration (LMCFI, 52h, bits 3-0: "DRAM
   Configuration Selection" in the programmer's guide). With 13 to 15 no
   bank answers. */
static const uint8_t gus_iw_bank_units[16][4] = {
    { 1,  0,  0,  0  },
    { 1,  1,  0,  0  },
    { 1,  1,  1,  1  },
    { 1,  4,  0,  0  },
    { 1,  4,  4,  4  },
    { 1,  1,  4,  0  },
    { 1,  1,  4,  4  },
    { 4,  0,  0,  0  },
    { 4,  4,  0,  0  },
    { 4,  4,  4,  4  },
    { 16, 0,  0,  0  },
    { 16, 16, 0,  0  },
    { 16, 16, 16, 16 },
    { 0,  0,  0,  0  },
    { 0,  0,  0,  0  },
    { 0,  0,  0,  0  }
};

/* Lays the InterWave's memory out as its DRAM configuration says. The chip
   puts the banks one after the other, each as long as the configuration
   names it, and hands the address to the bank as it is: a bank that holds
   less shows it again and again, an empty one and the addresses behind the
   last bank show nothing. gus->ram holds the four banks 4 MB apart, which
   is where 0Ch puts them.

   A real UltraSound PnP with 256 KB, 256 KB, 1 MB and 1 MB: with 0Ch the
   four are 4 MB apart; with 06h, as Gravis' IWINIT leaves it, 256 KB is the
   second bank's start, 512 KB the middle of the third, 1 MB its start and
   1.5 MB the middle of the fourth. The register is 0000h after power-on,
   which leaves the first 256 KB, and a reset of the synthesizer (4Ch) does
   not change it. The port at 3X7, DMA and the synthesizer go the same way,
   in the GF1 mode too, whose addresses behind the last bank read 00h. */
static void
gus_iw_map_ram(gus_t *gus)
{
    const uint8_t *units = gus_iw_bank_units[gus->lmc_dma_conf & 0x0f];
    int            slot  = 0;

    for (int b = 0; b < 4; b++) {
        for (int c = 0; c < units[b]; c++) {
            gus->iw_map_base[slot] = gus->iw_bank_mask[b] ? ((uint32_t) b << 22) : gus->gus_end_ram;
            gus->iw_map_mask[slot] = gus->iw_bank_mask[b];
            slot++;
        }
    }
    for (; slot < 64; slot++) {
        gus->iw_map_base[slot] = gus->gus_end_ram;
        gus->iw_map_mask[slot] = 0;
    }
}

/* Where an address of the sample memory lies in gus->ram: gus_end_ram or
   more where no memory answers. */
static uint32_t
gus_ram_at(const gus_t *gus, uint32_t addr)
{
    if (gus->type != GUS_INTERWAVE)
        return addr;

    addr &= gus->iw_enhanced ? 0xffffff : 0xfffff;
    return gus->iw_map_base[addr >> 18] | (addr & gus->iw_map_mask[addr >> 18]);
}

/* The InterWave without its enhanced mode (19h bit 0): it is a GF1 with 14
   to 32 voices and addresses of the GF1's width. The InterWave programmer's
   guide ("SMSI", "SUAI") has the voices' mode and upper address registers
   held at their defaults there. On a real UltraSound PnP the upper address
   does not count in the GF1 mode (a voice put 4 MB up plays from its low
   address again) and is back when the enhanced mode is entered again, also
   after a reset of the synthesizer (4Ch). The mode register is only held
   against writes: it reads what the enhanced mode wrote, and a voice left
   in the offset mode, on mu-law samples or on the ROM goes on like that in
   the GF1 mode. Only its bit 1 does not count there: every active voice
   runs. A write to either register in the GF1 mode puts the default back. */
static void
gus_iw_gf1_mode(gus_t *gus)
{
    gus->iw_enhanced = 0;
    /* the memory address has 20 bits here: 44h written A5h in the enhanced
       mode reads 05h from here on, on a real UltraSound PnP */
    gus->addr &= 0x0fffff;
    memset(gus->synth_upper, 0x00, sizeof(gus->synth_upper));
    for (int d = 0; d < 32; d++) {
        gus->start[d] &= 0x1fffffff;
        gus->end[d] &= 0x1fffffff;
        gus->cur[d] &= 0x1fffffff;
    }
}

static void
gus_iw_enhanced_mode(gus_t *gus)
{
    gus->iw_enhanced = 1;
    memcpy(gus->synth_upper, gus->synth_upper_set, sizeof(gus->synth_upper));
    for (int d = 0; d < 32; d++) {
        gus->start[d] = (gus->start[d] & 0x7fffffff) | ((uint64_t) (gus->synth_upper[d] & 0x03) << 31);
        gus->end[d]   = (gus->end[d] & 0x7fffffff) | ((uint64_t) (gus->synth_upper[d] & 0x03) << 31);
        gus->cur[d]   = (gus->cur[d] & 0x7fffffff) | ((uint64_t) (gus->synth_upper[d] & 0x03) << 31);
    }
}

/* The two registers as they are after power-on. */
static void
gus_iw_power_on(gus_t *gus)
{
    memset(gus->synth_mode, 0x02, sizeof(gus->synth_mode));
    memset(gus->synth_upper_set, 0x00, sizeof(gus->synth_upper_set));
    /* the pan position in the middle (the right offset registers: 0700h) */
    for (int d = 0; d < 32; d++) {
        gus->r_offset[d] = gus->r_offset_final[d] = 0x0700;
        gus->l_offset[d] = gus->l_offset_final[d] = 0x0000;
    }
    gus_iw_gf1_mode(gus);
}

/* A read of 8Fh: the IRQ the chip held is gone. The chip carries the
   acknowledge out when it next works on that voice (gus_voice_irq()). The
   voice's own pending bits (bit 7 of its control registers) go at once on
   the GF1 and with the rest on the InterWave. */
static void
gus_voice_irq_ack(gus_t *gus)
{
    if (gus->irq_wave) {
        if (gus->type != GUS_INTERWAVE)
            gus->waveirqs[gus->irq_voice] = 0;
        gus->irq_wave      = 0;
        gus->irq_wave_ack  = 1;
        gus->irq_ack_voice = gus->irq_voice;
    }
    if (gus->irq_ramp) {
        if (gus->type != GUS_INTERWAVE)
            gus->rampirqs[gus->irq_voice] = 0;
        gus->irq_ramp      = 0;
        gus->irq_ramp_ack  = 1;
        gus->irq_ack_voice = gus->irq_voice;
    }
}

/* Carries a pending acknowledge out, for the voice it was for. */
static void
gus_voice_irq_acked(gus_t *gus)
{
    if (gus->type == GUS_INTERWAVE) {
        if (gus->irq_wave_ack)
            gus->waveirqs[gus->irq_ack_voice] = 0;
        if (gus->irq_ramp_ack)
            gus->rampirqs[gus->irq_ack_voice] = 0;
    }
    gus->irq_wave_ack = 0;
    gus->irq_ramp_ack = 0;
}

/* The voices the chip works on in a frame: as many as 0Eh says on a GF1 and
   in the InterWave's GF1 mode (which keeps the frame of 14 for fewer), all 32
   in its enhanced mode. */
static int
gus_voices_worked(const gus_t *gus)
{
    int count = gus->voices;

    if (gus->type != GUS_INTERWAVE)
        return count;
    if (gus->iw_enhanced)
        return 32;
    if (((gus->gus_avoice & 0x1f) + 1) < count)
        count = (gus->gus_avoice & 0x1f) + 1;

    return count;
}

/* The AdLib and Sound Blaster emulation interrupts (a write to the AdLib data
   register, to 2x6 or 2xC, a read of 2xE, the InterWave's general purpose
   registers) are levels on IRQ channel 1: the line is up as long as one of
   their flags is, and a flag comes up only while its enable is set. A real
   UltraSound (board 3.7) and a real UltraSound PnP, each with its two IRQ
   channels on different lines, agree on that. What takes a flag down:

                            GF1 (board 3.7)            InterWave
     data (2x8 bit 0)       a read of 2x9              45h bit 1 cleared
     2x6, 2xC (bits 3, 4)   45h bit 5 cleared          the same
     2xE read (2xF bit 7)   a read of 2xE with the     a write to 2xB
                            enable (2xF bit 7) off     index 5
     general purpose        (no such registers)        a write to 2xB
                                                       index 5 */
static int
gus_emu_irq_level(const gus_t *gus)
{
    if (gus->sb_nmi)
        return 0;

    return (gus->ad_status & 0x19) || (gus->usrr & ((gus->type == GUS_INTERWAVE) ? 0xf8 : 0x80));
}

void
gus_update_int_status(gus_t *gus)
{
    int irq_pending       = 0;
    int midi_irq_pending  = 0;
    int intr_pending      = 0;
    int midi_intr_pending = 0;
    int codec_irq_active  = 0;

    /* The chip holds one voice's IRQ at a time (gus_voice_irq()), and 8Fh
       keeps that voice's number when there is none. */
    gus->irqstatus &= ~0x60;
    gus->irqstatus2 = (gus->irq_wave ? 0x00 : 0x80) | (gus->irq_ramp ? 0x00 : 0x40) | 0x20 | gus->irq_voice;
    if (gus->irq_wave)
        gus->irqstatus |= 0x20;
    if (gus->irq_ramp)
        gus->irqstatus |= 0x40;
    irq_pending = gus->irq_wave || gus->irq_ramp;
    if ((gus->tctrl & 4) && (gus->irqstatus & 0x04))
        irq_pending = 1; /*Timer 1 interrupt pending*/
    if ((gus->tctrl & 8) && (gus->irqstatus & 0x08))
        irq_pending = 1; /*Timer 2 interrupt pending*/
    if ((gus->irqstatus & 0x80) && (gus->dmactrl & 0x20))
        irq_pending = 1; /*DMA TC interrupt pending*/
    if ((gus->irqstatus & 0x80) && (gus->adc_ctrl & 0x20))
        irq_pending = 1; /*ADC DMA TC interrupt pending*/
    if (gus_emu_irq_level(gus))
        irq_pending = 1; /*AdLib or Sound Blaster emulation interrupt pending*/

    midi_irq_pending = gus->midi_status & MIDI_INT_MASTER;

    if (gus->irq == gus->irq_midi) {
        if (irq_pending || midi_irq_pending)
            intr_pending = 1;
        else
            intr_pending = 0;
    } else {
        if (irq_pending)
            intr_pending = 1;
        else
            intr_pending = 0;

        if (midi_irq_pending)
            midi_intr_pending = 1;
        else
            midi_intr_pending = 0;
    }

    if (gus->type == GUS_MAX || gus->type == GUS_INTERWAVE)
        codec_irq_active = (gus->ad1848.regs[24] & 0x70) ? 1 : 0;

    if (gus->irq != -1) {
        if (intr_pending)
            picint(1 << gus->irq);
        else if (!codec_irq_active)
            picintc(1 << gus->irq);
    }

    if ((gus->irq_midi != -1) && (gus->irq_midi != gus->irq)) {
        if (midi_intr_pending)
            picint(1 << gus->irq_midi);
        else
            picintc(1 << gus->irq_midi);
    }
}

/* An emulation interrupt: to NMI if the card sends them there, or the IRQ
   line goes up with the flag (gus_emu_irq_level()). */
static void
gus_emu_irq(gus_t *gus)
{
    if (gus->sb_nmi)
        nmi_raise();
    else
        gus_update_int_status(gus);
}

/* A flag of the AdLib status register whose interrupt 45h enables: bit 0 for
   a write to the data register (45h bit 1), bits 3 and 4 for writes to 2x6
   and 2xC (45h bit 5). Without the enable there is no flag. */
static void
gus_emu_flag(gus_t *gus, const uint8_t flag, const uint8_t enable)
{
    if (gus->sb_ctrl & enable) {
        gus->ad_status |= flag;
        gus_emu_irq(gus);
    }
}

void
gus_midi_update_int_status(gus_t *gus)
{
    gus->midi_status &= ~MIDI_INT_MASTER;
    if ((gus->midi_ctrl & MIDI_CTRL_TRANSMIT_MASK) == MIDI_CTRL_TRANSMIT && (gus->midi_status & MIDI_INT_TRANSMIT)) {
        gus->midi_status |= MIDI_INT_MASTER;
        gus->irqstatus |= GUS_INT_MIDI_TRANSMIT;
    } else
        gus->irqstatus &= ~GUS_INT_MIDI_TRANSMIT;

    if ((gus->midi_ctrl & MIDI_CTRL_RECEIVE) && (gus->midi_status & MIDI_INT_RECEIVE)) {
        gus->midi_status |= MIDI_INT_MASTER;
        gus->irqstatus |= GUS_INT_MIDI_RECEIVE;
    } else
        gus->irqstatus &= ~GUS_INT_MIDI_RECEIVE;

    gus_update_int_status(gus);
}

/* A byte the port has sent comes back in while the card loops its MIDI output
   to its input (mix control bit 5). A GF1 has one register for it: a byte
   that arrives while one waits there is lost and sets the overrun bit, as on
   a real UltraSound (board 3.7). The InterWave has a FIFO in front of the
   register (InterWave programmer's guide, "MIDI Receive FIFO and Register"),
   and 16 bytes wait in the two together: a real UltraSound PnP gives back
   16 bytes of 17 it looped, with the overrun bit set by the 17th. */
static void
gus_midi_loop_in(gus_t *gus, const uint8_t val)
{
    if (!(gus->midi_status & MIDI_INT_RECEIVE)) {
        gus->midi_rx = val;
        gus->midi_status |= MIDI_INT_RECEIVE;
    } else if ((gus->type == GUS_INTERWAVE) && (gus->midi_loop_used < (int) sizeof(gus->midi_loop)))
        gus->midi_loop[gus->midi_loop_used++] = val;
    else
        gus->midi_status |= MIDI_INT_OVERRUN;
}

/* The byte on the wire is out: a byte that waited behind it follows, and the
   port takes another one. */
static void
gus_midi_tx_complete(void *priv)
{
    gus_t *gus = priv;

    if (gus->latch_enable & 0x20)
        gus_midi_loop_in(gus, gus->midi_shift);

    if (gus->midi_held) {
        gus->midi_held  = 0;
        gus->midi_shift = gus->midi_hold;
        midi_tx_write(&gus->midi_tx, gus->midi_hold);
    }

    gus->midi_status |= MIDI_INT_TRANSMIT;
    gus_midi_update_int_status(gus);
}

static void
gus_record_resync(gus_t *gus)
{
    int pos = (gus->record_pos_write_mic - GUS_REC_SAFEFTY_MARGIN) & 0xFFFF;

    gus->record_pos_read = pos;

    for (int i = 0; i < GUS_REC_SAFEFTY_MARGIN; i++) {
        gus->record_buffer[pos] = 0;
        pos                     = (pos + 1) & 0xFFFF;
    }
}

void
gus_input_poll(void *priv)
{
    gus_t   *gus = (gus_t *) priv;
    uint32_t dma_result;

    timer_advance_u64(&gus->sample_timer, (uint64_t) gus->inputlatch);

    if (gus->adc_ctrl & 0x01) {
        dma_set_drq(gus->dma2, 1);
        const int diff = (int) (int16_t) (gus->record_pos_write_mic - gus->record_pos_read);
        if ((diff <= 0) || (diff > GUS_REC_MAX_MARGIN))
            gus_record_resync(gus);

        if (gus->adc_ctrl & 0x02) {
            if (gus->adc_ctrl & 0x04)
                dma_result = dma_channel_write(gus->dma2, (gus->adc_ctrl & 0x80) ? (((gus->record_buffer[gus->record_pos_read] >> 8) & 0xff) | (gus->record_buffer[gus->record_pos_read + 1] & 0xff00)) ^ 0x8080 : ((gus->record_buffer[gus->record_pos_read] >> 8) & 0xff) | (gus->record_buffer[gus->record_pos_read + 1] & 0xff00));
            else {
                dma_result = dma_channel_write(gus->dma2, (gus->adc_ctrl & 0x80) ? (gus->record_buffer[gus->record_pos_read] >> 8) ^ 0x80 : (gus->record_buffer[gus->record_pos_read] >> 8));
                dma_result = dma_channel_write(gus->dma2, (gus->adc_ctrl & 0x80) ? (gus->record_buffer[gus->record_pos_read + 1] >> 8) ^ 0x80 : (gus->record_buffer[gus->record_pos_read + 1] >> 8));
            }
        } else {
            if (gus->adc_ctrl & 0x04) {
                if (gus->rec_dma_ff) {
                    gus->rec_dma_data |= (gus->record_buffer[gus->record_pos_read] & 0xff00);
                    dma_result = dma_channel_write(gus->dma2, (gus->adc_ctrl & 0x80) ? gus->rec_dma_data ^ 0x8080 : gus->rec_dma_data);
                } else {
                    gus->rec_dma_data = (gus->record_buffer[gus->record_pos_read] >> 8) & 0xff;
                    dma_result = 0;
                }
            } else
                dma_result = dma_channel_write(gus->dma2, (gus->adc_ctrl & 0x80) ? (gus->record_buffer[gus->record_pos_read] >> 8) ^ 0x80 : (gus->record_buffer[gus->record_pos_read] >> 8));
            gus->rec_dma_ff = !gus->rec_dma_ff;
        }
        gus->record_pos_read += 2;
        gus->record_pos_read &= 0xFFFF;
        if (dma_result & DMA_OVER) {
            gus->adc_ctrl &= 0xfe;
            gus->irqstatus |= 0x80;
            gus->adc_irq = 1;
            gus_log(gus->log, "ADC DMA complete, firing IRQ\n");
            timer_disable(&gus->sample_timer);
        }
        dma_set_drq(gus->dma2, 0);
    } else {
        timer_disable(&gus->sample_timer);
    }
}

/* A general purpose register was read or written at its emulation address:
   its flag in the 2xF read, and its interrupt with the enable in 2xF. On the
   InterWave the flag comes only with the enable and is the interrupt, on IRQ
   channel 1 (a real UltraSound PnP; gus_emu_irq_level()). */
static void
gus_gp_event(gus_t *gus, const uint8_t enable, const uint8_t flag)
{
    if (gus->type == GUS_INTERWAVE) {
        if (gus->reg_ctrl & enable) {
            gus->usrr |= flag;
            gus_emu_irq(gus);
        }
        return;
    }

    if (gus->reg_ctrl & enable) {
        if (gus->sb_nmi)
            nmi_raise();
        else if (gus->irq_midi != -1)
            picint(1 << gus->irq_midi);
    }
    gus->usrr |= flag;
}

void
gus_gp_write(uint16_t addr, uint8_t val, void *priv)
{
    gus_t *gus = (gus_t *) priv;

    const int port = (addr == gus->cur_gp1) ? 0 : 1;

    gus_log(gus->log, "GUS GP write: port = %i, val = %02X\n", port, val);

    if (gus->reg_ctrl & 0x40) {
        switch (port) {
            case 0:
                gus->gp1_in = val;
                gus_gp_event(gus, 0x08, 0x08);
                break;
            case 1:
                gus->gp2_in = val;
                gus_gp_event(gus, 0x10, 0x20);
                break;
        }
    }
}

uint8_t
gus_gp_read(uint16_t addr, void *priv)
{
    gus_t  *gus = (gus_t *) priv;
    uint8_t ret = 0;

    const int port = (addr == gus->cur_gp1) ? 0 : 1;

    if (gus->reg_ctrl & 0x40) {
        switch (port) {
            case 0:
                ret = gus->gp1_out;
                gus_gp_event(gus, 0x08, 0x10);
                break;
            case 1:
                ret = gus->gp2_out;
                gus_gp_event(gus, 0x10, 0x40);
                break;
        }
    } else
        ret = 0xff;

    gus_log(gus->log, "GUS GP read: port = %i, val = %02X\n", port, ret);

    return ret;
}

/* The InterWave's global registers that the GF1 only takes writes to, as a
   real UltraSound PnP reads them: the DMA address (42h) and the memory
   address (43h, 44h) as they stand after use, the timers' counts (46h, 47h)
   and the DMA interleave registers (57h, 58h). An index with no register
   that can be read gives the index in both bytes (what its write left on
   the bus), and 5Fh gives 00h. */
static uint16_t
gus_iw_global_read(const gus_t *gus, const uint16_t other)
{
    switch (gus->global) {
        case 0x42:
            return (gus->dmaaddr >> 4) & 0xffff;
        case 0x43:
            return gus->addr & 0xffff;
        /* registers of one byte, at 3x5 */
        case 0x44:
            return ((gus->addr >> 8) & 0xff00) | (other & 0x00ff);
        case 0x46:
            return (gus->t1l << 8) | (other & 0x00ff);
        case 0x47:
            return (gus->t2l << 8) | (other & 0x00ff);
        case 0x57:
            return gus->lmc_il_ctrl;
        case 0x58:
            return gus->lmc_il_base;
        case 0x5f:
            return 0x0000;
        case 0x40:
        case 0x48:
        case 0x4a:
        case 0x4d ... 0x4f:
        case 0x54 ... 0x56:
        case 0x5e:
        case 0x61 ... 0x7f:
            return (gus->global << 8) | gus->global;
        default:
            break;
    }

    return other;
}

/* Where the general purpose registers answer once their address registers
   (2xB index 3 and 4) were written: at 3xxh on the GF1 cards; on the InterWave
   the compatibility register (59h) has address bits 9 and 8, bits 1-0 for
   register 1 and 3-2 for register 2. */
static void
gus_gp_remap(gus_t *gus, int set1, int set2)
{
    const int      iw  = (gus->type == GUS_INTERWAVE);
    const uint16_t gp1 = (iw ? ((gus->compat & 0x03) << 8) : 0x300) + gus->gp1_addr;
    const uint16_t gp2 = (iw ? ((gus->compat & 0x0c) << 6) : 0x300) + gus->gp2_addr;

    if (gus->cur_gp1 && (set1 || (gus->cur_gp1 != gp1))) {
        io_removehandler(gus->cur_gp1, 0x0001, gus_gp_read, NULL, NULL, gus_gp_write, NULL, NULL, gus);
        gus->cur_gp1 = 0;
        set1         = 1;
    }
    if (gus->cur_gp2 && (set2 || (gus->cur_gp2 != gp2))) {
        io_removehandler(gus->cur_gp2, 0x0001, gus_gp_read, NULL, NULL, gus_gp_write, NULL, NULL, gus);
        gus->cur_gp2 = 0;
        set2         = 1;
    }
    /* (address 000h, the InterWave's with 59h and the register at 0, is
       "nowhere" here) */
    if (set1 && gp1) {
        io_sethandler(gp1, 0x0001, gus_gp_read, NULL, NULL, gus_gp_write, NULL, NULL, gus);
        gus->cur_gp1 = gp1;
        gus_log(gus->log, "GUS GP 1 address change: new addr = %04X\n", gus->cur_gp1);
    }
    if (set2 && gp2) {
        io_sethandler(gp2, 0x0001, gus_gp_read, NULL, NULL, gus_gp_write, NULL, NULL, gus);
        gus->cur_gp2 = gp2;
        gus_log(gus->log, "GUS GP 2 address change: new addr = %04X\n", gus->cur_gp2);
    }
}

void
gus_write(uint16_t addr, uint8_t val, void *priv)
{
    gus_t   *gus = (gus_t *) priv;
    int      c;
    int      d;
    int      old;
    uint8_t  hi;
    uint16_t port;
    uint16_t csioport;

    ics2101_t *ics2101 = &gus->ics2101;
    uint8_t    mixer_ch;
    uint8_t    mixer_lr;

    uint8_t reset_old = gus->reset;

    gus_log(gus->log, "GUS write: port = %04X, val = %02X\n", addr, val);

    if ((addr == 0x388) || (addr == 0x389))
        port = addr;
    else
        port = addr & 0xf0f;

    /* A write may change what a voice at rest plays (gus_gf1_frame()): one
       to a voice's own registers (00h to 0Dh) that voice, the voice and
       register selects and the low data byte (which is held until the
       high one is written) none, any other write all of them. */
    if ((port == 0x305) && (gus->global <= 0x0d))
        gus->still &= ~(1u << gus->voice);
    else if ((port != 0x302) && (port != 0x303) && (port != 0x304))
        gus->still = 0;

    /* InterWave can swap the MIDI control/status and MIDI TX/RX ports */
    if (gus->type == GUS_INTERWAVE && (gus->iveri & 0x02) && (port == 0x300 || port == 0x301))
        port ^= 0x001;

    switch (port) {
        case 0x300: /*MIDI control*/
            old            = gus->midi_ctrl;
            gus->midi_ctrl = val;
            gus->uart_out  = ((val & 3) != 3);

            if ((val & 3) == 3) { /*Master reset*/
                gus->uart_in = 0;
                midi_tx_reset(&gus->midi_tx);
                gus->midi_status    = 0;
                gus->midi_r         = 0;
                gus->midi_w         = 0;
                gus->midi_used      = 0;
                gus->midi_held      = 0;
                gus->midi_loop_used = 0;
            } else if ((old & 3) == 3) {
                gus->midi_status |= MIDI_INT_TRANSMIT;
            } else if (gus->midi_ctrl & MIDI_CTRL_RECEIVE) {
                gus->uart_in = 1;
            }
            gus_midi_update_int_status(gus);
            break;
        case 0x301: /*MIDI data*/
            /* The port has a register in front of its transmitter (a real
               UltraSound, board 3.7, and the InterWave programmer's guide,
               "GMSR"). A byte written to the idle port goes out at once and
               the port stays ready for the next one, which waits in the
               register until the first is out. Only then the port is not
               ready, and a byte written to it replaces the one that waits. */
            if (!gus->uart_out)
                break;
            gus->midi_data = val;
            if (midi_tx_ready(&gus->midi_tx)) {
                gus->midi_shift = val;
                midi_tx_write(&gus->midi_tx, val);
            } else {
                gus->midi_hold = val;
                gus->midi_held = 1;
                gus->midi_status &= ~MIDI_INT_TRANSMIT;
            }
            gus_midi_update_int_status(gus);
            break;
        case 0x302: /*Voice select*/
            gus->voice = val & 31;
            if (gus->type == GUS_INTERWAVE)
                gus->voice_autoinc = val & 0x80;
            break;
        case 0x303: /*Global select*/
            gus->global = val;
            break;
        case 0x304: /*Global low*/
            /* A byte written here is held: it goes into the register
               together with the byte that is written to 3X5, and a
               register takes it only then (gf1.v, LPC-GUS: the data
               write is carried out on 3X5; a real UltraSound PnP: a word,
               then 56h to 3X4, reads the word back, and 78h to 3X5 then
               makes it 7856h). A word written to 3X4 is the two bytes one
               after the other on a GF1 card; the InterWave takes it whole
               (gus_iw_writew()). */
            gus->data_lo = val;
            break;
        case 0x305: /*Global high*/
            /* the low byte that was held, then the high one */
            hi  = val;
            val = gus->data_lo;
            switch (gus->global) {
                case 1: /*Frequency control*/
                    gus->freq[gus->voice] = (gus->freq[gus->voice] & 0xFF00) | val;
                    break;
                case 2: /*Start addr high*/
                    gus->startx[gus->voice] = (gus->startx[gus->voice] & 0xF807F) | (val << 7);
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->start[gus->voice]  = (gus->start[gus->voice] & 0x1FF00FFFF) | (val << 16);
                    else
                        gus->start[gus->voice]  = (gus->start[gus->voice] & 0x1F00FFFF) | (val << 16);
                    break;
                /* The start and end addresses have 4 bits of fraction:
                   the register's lowest five bits are not kept (gf1.v;
                   a real UltraSound PnP reads them as 0, and a loop whose
                   end was written as 10.1FFh turns at 10.1E0h). */
                case 3: /*Start addr low*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->start[gus->voice] = (gus->start[gus->voice] & 0x1FFFFFF00) | (val & 0xE0);
                    else
                        gus->start[gus->voice] = (gus->start[gus->voice] & 0x1FFFFF00) | (val & 0xE0);
                    break;
                case 4: /*End addr high*/
                    gus->endx[gus->voice] = (gus->endx[gus->voice] & 0xF807F) | (val << 7);
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->end[gus->voice]  = (gus->end[gus->voice] & 0x1FF00FFFF) | (val << 16);
                    else
                        gus->end[gus->voice]  = (gus->end[gus->voice] & 0x1F00FFFF) | (val << 16);
                    break;
                case 5: /*End addr low*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->end[gus->voice] = (gus->end[gus->voice] & 0x1FFFFFF00) | (val & 0xE0);
                    else
                        gus->end[gus->voice] = (gus->end[gus->voice] & 0x1FFFFF00) | (val & 0xE0);
                    break;

                case 9: /*Current volume*/
                    gus->rcur[gus->voice] = (gus->rcur[gus->voice] & ~(0xff << 6)) | (val << 6);
                    break;

                case 0xA: /*Current addr high*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->cur[gus->voice]  = (gus->cur[gus->voice] & 0x1FF00FFFF) | (val << 16);
                    else
                        gus->cur[gus->voice]  = (gus->cur[gus->voice] & 0x1F00FFFF) | (val << 16);
                    gus->curx[gus->voice] = (gus->curx[gus->voice] & 0xF807F00) | ((val << 7) << 8);
                    break;
                case 0xB: /*Current addr low*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->cur[gus->voice] = (gus->cur[gus->voice] & 0x1FFFFFF00) | val;
                    else
                        gus->cur[gus->voice] = (gus->cur[gus->voice] & 0x1FFFFF00) | val;
                    break;

                /* The InterWave's offsets and effects volumes have 12
                   bits, and the low byte of its effects address is not
                   kept: a real UltraSound PnP reads A5A5h back as A5A0h
                   from the former and 5A5Ah as 5A00h from the latter. */
                case 0xC: /* Right Offset (InterWave) */
                    if (gus->type == GUS_INTERWAVE)
                        gus->r_offset[gus->voice] = (val & 0xF0) | (gus->r_offset[gus->voice] & 0xFF00);
                    break;

                case 0x11: /* Synthesizer Effects Address High */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_addr[gus->voice] = (gus->effects_addr[gus->voice] & 0x1FF00FFFF) | (val << 16);
                    break;
                case 0x12: /* Synthesizer Effects Address Low */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_addr[gus->voice] = gus->effects_addr[gus->voice] & 0x1FFFFFF00;
                    break;
                case 0x13: /* Synthesizer Left Offset */
                    if (gus->type == GUS_INTERWAVE)
                        gus->l_offset[gus->voice] = (gus->l_offset[gus->voice] & 0xFF00) | (val & 0xF0);
                    break;
                case 0x16: /* Synthesizer Effects Volume */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_vol[gus->voice] = (gus->effects_vol[gus->voice] & 0xFF00) | (val & 0xF0);
                    break;
                case 0x1a: /* Synthesizer LFO Base Address */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lfo_base = (gus->lfo_base & 0xFF00) | val;
                    break;
                case 0x1b: /* Synthesizer Right Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        gus->r_offset_final[gus->voice] = (gus->r_offset_final[gus->voice] & 0xFF00) | (val & 0xF0);
                    break;
                case 0x1c: /* Synthesizer Left Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        gus->l_offset_final[gus->voice] = (gus->l_offset_final[gus->voice] & 0xFF00) | (val & 0xF0);
                    break;
                case 0x1d: /* Synthesizer Effects Volume Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_vol_final[gus->voice] = (gus->effects_vol_final[gus->voice] & 0xFF00) | (val & 0xF0);
                    break;

                case 0x42: /*DMA address low*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->dmaaddr = (gus->dmaaddr & 0xFFF000) | (val << 4);
                    else
                        gus->dmaaddr = (gus->dmaaddr & 0xFF000) | (val << 4);
                    break;

                case 0x43: /*Address low*/
                    if (gus->type == GUS_INTERWAVE)
                        gus->addr = (gus->addr & 0xFFFF00) | val;
                    else
                        gus->addr = (gus->addr & 0xFFF00) | val;
                    break;

                case 0x51: /* LMC 16-bit access */
                    if (gus->type == GUS_INTERWAVE) {
                        const uint32_t at = gus_ram_at(gus, gus->addr & 0xfffffe);

                        if (at < gus->gus_end_ram)
                            gus->ram[at] = ((gus->lmc_ctrl & 0x0c) == 0x08) ? (val ^ 0x80) : val;
                    }
                    break;

                case 0x52: /* LMC Configuration */
                    if (gus->type == GUS_INTERWAVE) {
                        gus->lmc_dma_conf = (gus->lmc_dma_conf & 0xFF00) | val;
                        gus_iw_map_ram(gus);
                    }
                    break;

                case 0x54: /* LMC Record FIFO Base */
                    break;

                case 0x55: /* LMC Playback FIFO Base */
                    break;

                case 0x56: /* LMC FIFO Size */
                    break;

                case 0x57: /* LMC DMA Interleave Control */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lmc_il_ctrl = (gus->lmc_il_ctrl & 0xff00) | val;
                    break;

                case 0x58: /* LMC DMA Interleave Base */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lmc_il_base = (gus->lmc_il_base & 0xff00) | val;
                    break;

                default:
                    break;
            }
            val = hi;
            switch (gus->global) {
                case 0: /*Voice control*/
                    gus->ctrl[gus->voice] = val & 0x7f;

                    old                       = gus->waveirqs[gus->voice];
                    gus->waveirqs[gus->voice] = ((val & 0xa0) == 0xa0) ? 1 : 0;
                    if (gus->waveirqs[gus->voice] != old)
                        gus_update_int_status(gus);
                    break;
                case 1: /*Frequency control*/
                    gus->freq[gus->voice] = (gus->freq[gus->voice] & 0xFF) | (val << 8);
                    break;
                case 2: /*Start addr high*/
                    gus->startx[gus->voice] = (gus->startx[gus->voice] & 0x07FFF) | (val << 15);
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->start[gus->voice]  = (gus->start[gus->voice] & 0x180FFFFFF) | ((val & 0x7F) << 24);
                    else
                        gus->start[gus->voice]  = (gus->start[gus->voice] & 0x00FFFFFF) | ((val & 0x1F) << 24);
                    break;
                case 3: /*Start addr low*/
                    gus->startx[gus->voice] = (gus->startx[gus->voice] & 0xFFF80) | (val & 0x7F);
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->start[gus->voice]  = (gus->start[gus->voice] & 0x1FFFF00FF) | (val << 8);
                    else
                        gus->start[gus->voice]  = (gus->start[gus->voice] & 0x1FFF00FF) | (val << 8);
                    break;
                case 4: /*End addr high*/
                    gus->endx[gus->voice] = (gus->endx[gus->voice] & 0x07FFF) | (val << 15);
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->end[gus->voice]  = (gus->end[gus->voice] & 0x180FFFFFF) | ((val & 0x7F) << 24);
                    else
                        gus->end[gus->voice]  = (gus->end[gus->voice] & 0x00FFFFFF) | ((val & 0x1F) << 24);
                    break;
                case 5: /*End addr low*/
                    gus->endx[gus->voice] = (gus->endx[gus->voice] & 0xFFF80) | (val & 0x7F);
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->end[gus->voice]  = (gus->end[gus->voice] & 0x1FFFF00FF) | (val << 8);
                    else
                        gus->end[gus->voice]  = (gus->end[gus->voice] & 0x1FFF00FF) | (val << 8);
                    break;

                case 6: /*Ramp frequency*/
                    gus->rrate[gus->voice] = val;
                    gus->rfreq[gus->voice] = (int) ((double) ((val & 63) * (1 << 10)) / (double) (1 << (3 * (val >> 6))));
                    break;
                case 7: /*Ramp start*/
                    gus->rstart[gus->voice] = val << 14;
                    break;
                case 8: /*Ramp end*/
                    gus->rend[gus->voice] = val << 14;
                    break;
                case 9: /*Current volume*/
                    gus->rcur[gus->voice] = (gus->rcur[gus->voice] & ~(0xff << 14)) | (val << 14);
                    break;

                case 0xA: /*Current addr high*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->cur[gus->voice]  = (gus->cur[gus->voice] & 0x180FFFFFF) | ((val & 0x7F) << 24);
                    else
                        gus->cur[gus->voice]  = (gus->cur[gus->voice] & 0x00FFFFFF) | ((val & 0x1F) << 24);
                    gus->curx[gus->voice] = (gus->curx[gus->voice] & 0x07FFF00) | ((val << 15) << 8);
                    break;
                case 0xB: /*Current addr low*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->cur[gus->voice]  = (gus->cur[gus->voice] & 0x1FFFF00FF) | (val << 8);
                    else
                        gus->cur[gus->voice]  = (gus->cur[gus->voice] & 0x1FFF00FF) | (val << 8);
                    gus->curx[gus->voice] = (gus->curx[gus->voice] & 0xFFF8000) | ((val & 0x7F) << 8);
                    break;
                case 0xC: /*Pan*/
                    /* the InterWave's right offset register: its pan
                       position is in bits 11-8 of it (gus_iw_mix_voice()) */
                    if (gus->type == GUS_INTERWAVE)
                        gus->r_offset[gus->voice] = (val << 8) | (gus->r_offset[gus->voice] & 0xFF);
                    gus->pan_r[gus->voice] = (val & 0xf);
                    break;
                case 0xD: /*Ramp control*/
                    old                       = gus->rampirqs[gus->voice];
                    gus->rctrl[gus->voice]    = val & 0x7F;
                    gus->rampirqs[gus->voice] = ((val & 0xa0) == 0xa0) ? 1 : 0;
                    if (gus->rampirqs[gus->voice] != old)
                        gus_update_int_status(gus);
                    break;

                case 0xE:
                    gus->gus_avoice = val;
                    if (gus->type != GUS_INTERWAVE) {
                        /* The GF1 works on as many voices as the five bits
                           say, from one on, and its frame gets shorter
                           with them (gus_update_samp_rate()); the other
                           bits do not count. On a real UltraSound (board
                           3.7) with C5h written voice 5 runs and voice 6
                           does not, and 05h, 45h and 85h do the same. */
                        gus->voices = (val & 0x1f) + 1;
                        gus->global = val;
                    } else {
                        /* the InterWave keeps the frame of 14 voices below
                           that (gus_iw_frame() works on those written) */
                        gus->voices = (val & 63) + 1;
                        if (gus->voices > 32)
                            gus->voices = 32;
                        if (gus->voices < 14)
                            gus->voices = 14;
                    }
                    /* An acknowledge that waits for a voice the chip no
                       longer works on is carried out here. A real
                       UltraSound (board 3.7) that gets 0Eh = CDh right
                       after the read of 8Fh may keep it waiting instead,
                       and then takes no more IRQs of that kind until it
                       is reset: with voice 31 held never, with voice 20
                       in 6 of 24 runs, with voice 14 in 10 of 12, and
                       never when two frames lie between. Where the chip
                       is in its frame decides, which is not known here. */
                    if ((gus->irq_wave_ack || gus->irq_ramp_ack) && (gus->irq_ack_voice >= gus_voices_worked(gus)))
                        gus_voice_irq_acked(gus);
                    gus_update_samp_rate(gus);
                    break;

                case 0x10: /* Synthesizer Upper Address */
                    /* in the GF1 mode a write puts the default back */
                    if (gus->type == GUS_INTERWAVE && !gus->iw_enhanced)
                        gus->synth_upper_set[gus->voice] = 0x00;
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced) {
                        /* two bits (FFh reads back as 03h) */
                        val &= 0x03;
                        gus->synth_upper[gus->voice] = gus->synth_upper_set[gus->voice] = val;
                        gus->start[gus->voice]  = (gus->start[gus->voice] & 0x7FFFFFFF) | ((uint64_t) (val & 0x03) << 31);
                        gus->end[gus->voice]  = (gus->end[gus->voice] & 0x7FFFFFFF) | ((uint64_t) (val & 0x03) << 31);
                        gus->cur[gus->voice]  = (gus->cur[gus->voice] & 0x7FFFFFFF) | ((uint64_t) (val & 0x03) << 31);
                    }
                    break;
                case 0x11: /* Synthesizer Effects Address High */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_addr[gus->voice] = (gus->effects_addr[gus->voice] & 0x180FFFFFF) | ((val & 0x7F) << 24);
                    break;
                case 0x12: /* Synthesizer Effects Address Low */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_addr[gus->voice] = (gus->effects_addr[gus->voice] & 0x1FFFF00FF) | (val << 8);
                    break;
                case 0x13: /* Synthesizer Left Offset */
                    if (gus->type == GUS_INTERWAVE)
                        gus->l_offset[gus->voice] = (gus->l_offset[gus->voice] & 0xFF) | (val << 8);
                    break;
                case 0x14: /* Synthesizer Effects Output Accumulator Select */
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->effects_accum[gus->voice] = val;
                    else
                        gus->effects_accum[gus->voice] = 0;
                    break;
                case 0x15: /* Synthesizer Mode */
                    /* in the GF1 mode a write puts the default back */
                    if (gus->type == GUS_INTERWAVE && !gus->iw_enhanced)
                        gus->synth_mode[gus->voice] = 0x02;
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced) {
                        /* bits 3 and 2 are not there (FFh reads back as F3h) */
                        val &= 0xf3;
                        gus->synth_mode[gus->voice] = val;
                        gus_log(gus->log, "Synth mode set for voice %i, now using %s for samples, enhanced offset %sabled\n", gus->voice, (val & 0x80) ? "ROM" : "DRAM", (val & 0x20) ? "En" : "Dis");
                    }
                    break;
                case 0x16: /* Synthesizer Effects Volume */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_vol[gus->voice] = (gus->effects_vol[gus->voice] & 0xFF) | (val << 8);
                    break;
                /* The LFO registers: a write in the GF1 mode, where they
                   read 00h, leaves 00h in them. */
                case 0x17: /* Synthesizer Frequency LFO */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lfo_freq[gus->voice] = gus->iw_enhanced ? val : 0x00;
                    break;
                case 0x18: /* Synthesizer Volume LFO */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lfo_vol[gus->voice] = gus->iw_enhanced ? val : 0x00;
                    break;
                case 0x19: /* Synthesizer Global Mode */
                    if (gus->type == GUS_INTERWAVE) {
                        gus->synth_global = val;
                        if (val & 0x01)
                            gus_iw_enhanced_mode(gus);
                        else
                            gus_iw_gf1_mode(gus);
                        if (val & 0x02) {
                            gus_log(gus->log, "Synth mode changed, LFOs Enabled\n");
                            gus->lfo_cur_voice = 0;
                            gus->lfo_cur_mode = 0;
                        }
                        gus_log(gus->log, "Synth mode changed, currently in %s mode\n", gus->iw_enhanced ? "Enhanced" : "Compatibility");
                        /* the enhanced mode runs 32 voices at 44.1 kHz,
                           the GF1 mode the count of 0Eh at its rate */
                        gus_update_samp_rate(gus);
                    }
                    break;
                case 0x1a: /* Synthesizer LFO Base Address */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lfo_base = (gus->lfo_base & 0xFF) | (val << 8);
                    break;
                case 0x1b: /* Synthesizer Right Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        gus->r_offset_final[gus->voice] = (gus->r_offset_final[gus->voice] & 0xFF) | (val << 8);
                    break;
                case 0x1c: /* Synthesizer Left Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        gus->l_offset_final[gus->voice] = (gus->l_offset_final[gus->voice] & 0xFF) | (val << 8);
                    break;
                case 0x1d: /* Synthesizer Effects Volume Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        gus->effects_vol_final[gus->voice] = (gus->effects_vol_final[gus->voice] & 0xFF) | (val << 8);
                    break;

                case 0x41: /*DMA*/
                    /* The InterWave's width bit (bit 2) is read-only: it
                       is the width of the DMA channel (the programmer's
                       guide, "LDMACI"). A real UltraSound PnP on DMA 7
                       puts the data in the same place with the bit
                       written clear, and reads it back set. */
                    if (gus->type == GUS_INTERWAVE)
                        val = (val & ~0x04) | ((gus->dma >= 4) ? 0x04 : 0x00);
                    if (val & 1 && gus->dma != -1) {
                        if (val & 2) {
                            c = 0;
                            while (c < 65536) {
                                int dma_result;
                                if (val & 0x04) {
                                    uint32_t gus_addr = 0;
                                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                                        gus_addr = ((gus->dmaaddr & 0x7fffff) << 1);
                                    else
                                        gus_addr = (gus->dmaaddr & 0xc0000) |
                                                   ((gus->dmaaddr & 0x1ffff) << 1);
                                    gus_addr = gus_ram_at(gus, gus_addr);

                                    if (gus_addr < gus->gus_end_ram)
                                        d                 = gus->ram[gus_addr];
                                    else
                                        d                 = 0x00;

                                    if ((gus_addr + 1) < gus->gus_end_ram)
                                        d                 |= (gus->ram[gus_addr + 1] << 8);

                                    dma_result = dma_channel_write(gus->dma, d);
                                    if (dma_result == DMA_NODATA)
                                        break;
                                } else {
                                    const uint32_t at = gus_ram_at(gus, gus->dmaaddr);

                                    if (at < gus->gus_end_ram)
                                        d = gus->ram[at];
                                    else
                                        d = 0x00;

                                    dma_result = dma_channel_write(gus->dma, d);
                                    if (dma_result == DMA_NODATA)
                                        break;
                                }
                                gus->dmaaddr++;
                                if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                                    gus->dmaaddr &= 0xffffff;
                                else
                                    gus->dmaaddr &= 0xfffff;
                                c++;
                                if (dma_result & DMA_OVER) {
                                    gus->dmaover = 1;
                                    break;
                                }
                            }
                            gus->dmactrl = val & ~0x40;
                            /* at the terminal count the enable bit falls,
                               as after an upload: 41h reads 66h and then
                               26h on a real UltraSound PnP. Only a
                               terminal count is an end (see the upload). */
                            if (gus->dmaover) {
                                gus->dmaover = 0;
                                gus->dmactrl &= 0xfe;
                                gus->irqnext = 1;
                            }
                        } else {
                            c = 0;
                            while (c < 65536) {
                                d = dma_channel_read(gus->dma);
                                if (d == DMA_NODATA)
                                    break;
                                if (val & 0x04) {
                                    uint32_t gus_addr = 0;
                                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                                        gus_addr = ((gus->dmaaddr & 0x7fffff) << 1);
                                    else
                                        gus_addr = (gus->dmaaddr & 0xc0000) |
                                                   ((gus->dmaaddr & 0x1ffff) << 1);
                                    /* The invert bit turns unsigned samples into
                                       signed ones: the top bit of every byte
                                       of 8-bit data, of the high byte only
                                       of 16-bit data (bit 6). A real
                                       UltraSound (board 3.7) on DMA 7. */
                                    if (val & 0x80)
                                        d ^= (val & 0x40) ? 0x8000 : 0x8080;
                                    gus_addr = gus_ram_at(gus, gus_addr);

                                    if (gus_addr < gus->gus_end_ram)
                                        gus->ram[gus_addr]     = d & 0xff;

                                    if ((gus_addr + 1) < gus->gus_end_ram)
                                        gus->ram[gus_addr + 1] = (d >> 8) & 0xff;
                                } else {
                                    /* On an 8-bit channel the high byte of
                                       16-bit data is the one at the odd
                                       address (gf1.v: every other byte). */
                                    const uint32_t at = gus_ram_at(gus, gus->dmaaddr);

                                    if ((val & 0x80) && (!(val & 0x40) || (gus->dmaaddr & 1)))
                                        d ^= 0x80;

                                    if (at < gus->gus_end_ram)
                                        gus->ram[at] = d;
                                }
                                gus->dmaaddr++;
                                if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                                    gus->dmaaddr &= 0xffffff;
                                else
                                    gus->dmaaddr &= 0xfffff;
                                c++;
                                if (d & DMA_OVER) {
                                    gus->dmaover = 1;
                                    break;
                                }
                            }
                            gus->dmactrl = val & ~0x40;
                            /* Only a terminal count is an end. A start
                               that the DMA controller does not serve (its
                               channel has reached its count and is
                               masked) moves nothing and raises nothing,
                               and the enable bit stays: on a real
                               UltraSound PnP 41h = 21h written again after
                               an upload's end leaves 2x6 at 00h and reads
                               back 25h. Thunder Zone's IRQ handler does
                               that after every upload. */
                            if (gus->dmaover) {
                                gus->dmaover = 0;
                                gus->dmactrl &= 0xfe;
                                gus->irqnext = 1;
                            }
                        }
                    } else
                        gus->dmactrl = val & ~0x40;
                    break;

                case 0x42: /*DMA address low*/
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->dmaaddr = (gus->dmaaddr & 0xF00FF0) | (val << 12);
                    else
                        gus->dmaaddr = (gus->dmaaddr & 0xFF0) | (val << 12);
                    break;

                case 0x43: /*Address low*/
                    if (gus->type == GUS_INTERWAVE)
                        gus->addr = (gus->addr & 0xff00ff) | (val << 8);
                    else
                        gus->addr = (gus->addr & 0xf00ff) | (val << 8);
                    break;
                case 0x44: /*Address high*/
                    /* the InterWave's other four bits are the enhanced
                       mode's (gus_iw_gf1_mode()) */
                    if (gus->type == GUS_INTERWAVE && gus->iw_enhanced)
                        gus->addr = (gus->addr & 0x00ffff) | ((val << 16) & 0xff0000);
                    else
                        gus->addr = (gus->addr & 0x0ffff) | ((val << 16) & 0xf0000);
                    break;
                case 0x45: /*Timer control*/
                    /* six bits, on the GF1 and on the InterWave */
                    val &= 0x3f;
                    /* without its enable a timer's IRQ is gone, from 2x6
                       and from bits 2 and 1 of 2x8 */
                    if (!(val & 4)) {
                        gus->irqstatus &= ~4;
                        gus->ad_status &= ~0x04;
                    }
                    if (!(val & 8)) {
                        gus->irqstatus &= ~8;
                        gus->ad_status &= ~0x02;
                    }
                    if (!(val & 0x20))
                        gus->ad_status &= ~0x18;
                    /* the InterWave's data flag goes with its enable, the
                       GF1's with a read of the data register */
                    if (!(val & 0x02) && (gus->type == GUS_INTERWAVE))
                        gus->ad_status &= ~0x01;
                    gus->tctrl   = val;
                    gus->sb_ctrl = val;
                    gus_update_int_status(gus);
                    break;
                /* The count a timer starts from. A timer that is not
                   started takes it on every tick of its clock, a started
                   one when it runs out (gus_poll_timer_1()). */
                case 0x46: /*Timer 1*/
                    gus->t1l = val;
                    break;
                case 0x47: /*Timer 2*/
                    gus->t2l = val;
                    break;

                case 0x48: /*ADC Sample Rate*/
                    gus->adc_srate = val;
                    /* SDK 2.6.1.6: rate = 9878400 / (16 * (FREQ + 2)) */
                    uint32_t freq = 9878400 / (16 * (val + 2));
                    if (freq > 44100)
                        freq = 44100;
                    gus->adc_freq   = freq;
                    gus->inputlatch = ((double) TIMER_USEC * (1000000.0 / gus->adc_freq));
                    gus_log(gus->log, "GUS ADC samplerate set to %i, val = %02X\n", gus->adc_freq, gus->adc_srate);
                    break;
                case 0x49: /*ADC Sample Control*/
                    /* This is the ADC equivalent of index 41h DMA Control and is relied on by MegaEM 3.x */
                    gus->adc_ctrl = val;
                    gus->adc_ctrl &= ~0x40;
                    gus->rec_dma_ff = 0;
                    if (val & 1)
                        timer_set_delay_u64(&gus->sample_timer, (uint64_t) gus->inputlatch);
                    gus_log(gus->log, "GUS DMA Control write! new val = %02X\n", val);
                    break;

                case 0x4B: /*Joystick trim DAC*/
                    gus->joy_trim = val;
                    break;

                case 0x4c: /*Reset*/
                    gus_log(gus->log, "GUS reset: new val = %02X\n", val);
                    gus->reset = val;
                    /* the reset bit drops the voice IRQ the chip holds (gf1.v) */
                    if (!(val & 0x01)) {
                        gus->irq_wave     = 0;
                        gus->irq_ramp     = 0;
                        gus->irq_wave_ack = 0;
                        gus->irq_ramp_ack = 0;
                        /* and on the InterWave the voice number with it
                           (a real UltraSound PnP reads E0h from 8Fh then) */
                        if (gus->type == GUS_INTERWAVE)
                            gus->irq_voice = 0;
                        /* And 45h with the timers and the flags it
                           enables: on a real UltraSound (board 3.7) 45h,
                           2x6 and 2x8 read 00h from here on (they were
                           22h, 10h and 09h, or 04h and C4h with a timer
                           running), and a timer that ran raises nothing
                           after the reset. The board's 2xE flag stays. */
                        gus->tctrl = gus->sb_ctrl = 0;
                        gus->ad_status            = 0;
                        gus->ad_timer_ctrl        = 0;
                        gus->t1on = gus->t2on = 0;
                        gus->irqstatus &= ~0x0c;
                        gus_update_int_status(gus);
                    }
                    if (gus->type == GUS_INTERWAVE && !(reset_old & 0x01) && (val & 0x01)) {
                        gus_log(gus->log, "InterWave reset to GUS-compatible mode!\n");
                        /* The memory configuration (52h) stays: a real
                           UltraSound PnP reads 0086h before, during and
                           after this reset. */
                        gus->lmc_ctrl &= 0xfc; /* Clear Auto-increment and DRAM/ROM select bits */
                        gus->synth_global = 0;
                        gus_iw_gf1_mode(gus);
                        gus_update_samp_rate(gus);
                        gus->irqstatus2 = 0;
                        gus->sb_ctrl = 0;
                        gus->ad_data = 0;
                        gus->ad_status = 0;
                        gus->adc_ctrl = 0;
                        gus->adc_irq = 0;
                        gus->irqstatus &= ~0x90; /* Clear DMA TC and emulation interrupts */
                    }
                    break;

                case 0x50: /* LMC DMA Start Address High */
                    if (gus->type == GUS_INTERWAVE) {
                        gus->lmc_dma_high = val;
                        gus->dmaaddr = (gus->dmaaddr & 0x0FFFF0) | (((val & 0xf0) >> 4) << 20) | (val & 0xf);
                    }
                    break;

                case 0x51: /* LMC 16-bit access */
                    if (gus->type == GUS_INTERWAVE) {
                        const uint32_t at = gus_ram_at(gus, gus->addr | 1);

                        if (at < gus->gus_end_ram)
                            gus->ram[at] = ((gus->lmc_ctrl & 0x0c) == 0x0c) ? (val ^ 0x80) : val;
                        if (gus->lmc_ctrl & 1)
                            gus->addr += 2;
                        gus->addr &= 0xffffff;
                    }
                    break;

                case 0x52: /* LMC Configuration */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lmc_dma_conf = (gus->lmc_dma_conf & 0xFF) | (val << 8);
                    break;

                case 0x53: /* LMC Control */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lmc_ctrl = val & 0x0f;
                    break;

                case 0x54: /* LMC Record FIFO Base */
                    break;

                case 0x55: /* LMC Playback FIFO Base */
                    break;

                case 0x56: /* LMC FIFO Size */
                    break;

                /* DMA interleave is not done here; the two registers
                   read back what was written. */
                case 0x57: /* LMC DMA Interleave Control */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lmc_il_ctrl = (gus->lmc_il_ctrl & 0x00ff) | ((val & 0x07) << 8);
                    break;

                case 0x58: /* LMC DMA Interleave Base */
                    if (gus->type == GUS_INTERWAVE)
                        gus->lmc_il_base = (gus->lmc_il_base & 0x00ff) | (val << 8);
                    break;

                case 0x59: /* Compatibility */
                    if (gus->type == GUS_INTERWAVE) {
                        gus->compat = val;
                        gus_gp_remap(gus, 0, 0);
                    }
                    break;

                case 0x5a: /* Decode Control */
                    if (gus->type == GUS_INTERWAVE) {
                        gus->dec_ctrl = val;
                        if (val & 0x80)
                            ad1848_setirq(&gus->ad1848, gus->irq2);
                        else
                            ad1848_setirq(&gus->ad1848, gus->irq);
                    }
                    break;

                case 0x5b: /*Version Number */
                    if (gus->type == GUS_INTERWAVE)
                        gus->iveri = (val & 0x0f) | gus->iw_rev;
                    break;

                case 0x5c: /* MPU-401 Emulation Control A */
                    if (gus->type == GUS_INTERWAVE)
                        gus->mpu401a = val;
                    break;

                case 0x5d: /* MPU-401 Emulation Control B */
                    if (gus->type == GUS_INTERWAVE)
                        gus->mpu401b = val;
                    break;

                case 0x60: /* Emulation IRQ */
                    if (gus->type == GUS_INTERWAVE) {
                        gus->emuirq = val & 0x83;
                        if (gus->cur_sb_irq != 0) {
                            if (val & 0x01)
                                picint(1 << gus->cur_sb_irq);
                            else
                                picintc(1 << gus->cur_sb_irq);
                        }
                        if (gus->cur_mpu_irq != 0) {
                            if (val & 0x02)
                                picint(1 << gus->cur_mpu_irq);
                            else
                                picintc(1 << gus->cur_mpu_irq);
                        }
                    }
                    break;


                default:
                    break;
            }
            /* The enhanced mode's auto-increment (bit 7 of the voice
               select): the register index goes up by one with every data
               write. On a real UltraSound PnP three words written after
               index 01h land in registers 01h, 02h and 03h of the selected
               voice and leave the index at 04h; in the GF1 mode the bit
               does nothing and reads 0. */
            if ((gus->type == GUS_INTERWAVE) && gus->iw_enhanced && gus->voice_autoinc)
                gus->global = (gus->global + 1) & 0xff;
            break;
        case 0x307: /*DRAM access*/
        {
            const uint32_t at = gus_ram_at(gus, gus->addr);

            if (at < gus->gus_end_ram)
                gus->ram[at] = ((gus->type == GUS_INTERWAVE) && (gus->lmc_ctrl & 0x08)) ? (val ^ 0x80) : val;
            if (gus->lmc_ctrl & 1)
                gus->addr++;
            gus_log(gus->log, "GUS write: port = %04X, val = %02X, gus_addr = %08X\n", addr, val, gus->addr);
            break;
        }
        case 0x208:
        case 0x388:
            gus->adcommand = val;
            break;

        case 0x389:
        case 0x209:
            if ((gus->tctrl & GUS_TIMER_CTRL_AUTO) || gus->adcommand != 4) {
                gus->ad_data = val;
                gus_emu_flag(gus, 0x01, 0x02);
            } else if (!(gus->tctrl & GUS_TIMER_CTRL_AUTO) && gus->adcommand == 4) {
                if (val & 0x80) {
                    gus->ad_status &= ~0x60;
                } else {
                    /* Bits 0 and 1 start the timers, and stop them. */
                    gus->ad_timer_ctrl = val;
                    gus->t1on          = !!(val & 0x01);
                    gus->t2on          = !!(val & 0x02);
                }
            }
            break;

        case 0x200:
            gus->latch_enable = val;
            /* Line out disable bit also mutes CD audio */
            if (gus->type == GUS_MAX || gus->type == GUS_INTERWAVE || gus->daughter) {
                if (val & 0x02) {
                    gus->ad1848.cd_vol_l = 0;
                    gus->ad1848.cd_vol_r = 0;
                } else
                    ad1848_update_cd_vol(&gus->ad1848);
            }
            break;

        case 0x20b:
            switch (gus->reg_ctrl & 0x07) {
                case 0:
                    /* With 59h bit 4 clear the InterWave does not take
                       the line selections (bits 5-0) of these two
                       registers; bits 7 and 6 it takes (the programmer's
                       guide, "ICMPTI"). Gravis' IWSBOS sends the emulation
                       interrupts to NMI that way. */
                    if (gus->type == GUS_INTERWAVE && !(gus->compat & 0x10))
                        val = (val & 0xc0) | (((gus->latch_enable & 0x40) ? gus->irq_ctrl : gus->dma_ctrl) & 0x3f);
                    if (gus->latch_enable & 0x40) {
                        gus->irq_ctrl = val;
                        gus->irq = gus_gf1_irqs[val & 7];

                        if (val & 0x40) {
                            if (gus->irq == -1)
                                gus->irq = gus->irq_midi = gus_gf1_irqs[(val >> 3) & 7];
                            else
                                gus->irq_midi = gus->irq;
                        } else
                            gus->irq_midi = gus_midi_irqs[(val >> 3) & 7];

                        if (gus->type == GUS_MAX || gus->type == GUS_INTERWAVE)
                            ad1848_setirq(&gus->ad1848, gus->irq);

                        gus->sb_nmi = val & 0x80;

                        /* Store the second IRQ even when in combine IRQs mode: while MIDI won't use it MegaEM 3.x does */
                        gus->irq2 = gus_midi_irqs[(val >> 3) & 7];

                        gus_log(gus->log, "GUS IRQ changed: New IRQ1 = %i, New IRQ2 = %i, NMI %sabled\n", gus->irq, gus->irq2, gus->sb_nmi ? "En" : "Dis");
                        gus_log(gus->log, "GUS IRQ register val = %02X, Shared IRQ %sabled\n", val, (val & 0x40) ? "En" : "Dis");

                    } else {
                        gus->dma_ctrl = val;
                        gus->dma = gus_dma_of(gus, val);

                        if (val & 0x40) {
                            if (gus->dma == -1)
                                gus->dma = gus->dma2 = gus_dma_of(gus, val >> 3);
                            else
                                gus->dma2 = gus->dma;
                        } else
                            gus->dma2 = gus_dma_of(gus, val >> 3);

                        gus_log(gus->log, "GUS DMA changed: New DMA1 = %i, New DMA2 = %i\n", gus->dma, gus->dma2);
                        gus_log(gus->log, "GUS DMA register val = %02X\n", val);

                        if (gus->type == GUS_MAX || gus->type == GUS_INTERWAVE) {
                            ad1848_setdma(&gus->ad1848, gus->dma2);
                            if (gus->dma2 != gus->dma)
                                ad1848_setdma2(&gus->ad1848, gus->dma);
                            else
                                ad1848_setdma2(&gus->ad1848, 4);
                        }

                        /* Bit 7 of this register fires/clears the secondary IRQ when in combine IRQs mode
                           (on the InterWave in that mode alone: the programmer's guide, "UDCI") */
                        if ((gus->irq2 > 0) && ((gus->type != GUS_INTERWAVE) || (gus->irq_ctrl & 0x40))) {
                            if (val & 0x80)
                                picint(1 << gus->irq2);
                            else
                                picintc(1 << gus->irq2);
                        }
                    }
                    break;
                case 1:
                    if (gus->type > GUS_CLASSIC)
                        gus->gp1_out = val;
                    break;
                case 2:
                    if (gus->type > GUS_CLASSIC)
                        gus->gp2_out = val;
                    break;
                case 3:
                    if (gus->type > GUS_CLASSIC) {
                        gus->gp1_addr = val;
                        gus_gp_remap(gus, 1, 0);
                    }
                    break;
                case 4:
                    if (gus->type > GUS_CLASSIC) {
                        gus->gp2_addr = val;
                        gus_gp_remap(gus, 0, 1);
                    }
                    break;
                case 5:
                    /* the flags of the 2xF read, and on the InterWave
                       their interrupt with them; a GF1 board's 2xE flag
                       is not among them (gus_emu_irq_level()) */
                    if (gus->type == GUS_INTERWAVE) {
                        gus->usrr = 0;
                        gus_update_int_status(gus);
                    } else if (gus->type > GUS_CLASSIC)
                        gus->usrr &= 0x80;
                    break;
                case 6:
                    if (gus->type > GUS_CLASSIC && gus->type != GUS_INTERWAVE) {
                        if ((gus->type != GUS_ACE) && (gus->type != GUS_EXTREME) && (gus->type != GUS_VIPERMAX)) {
                            if (!(val & 0x2) && (gus->jumper & 0x2))
                                io_removehandler(0x0100 + gus->base, 0x0002, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
                            else if ((val & 0x2) && !(gus->jumper & 0x2))
                                io_sethandler(0x0100 + gus->base, 0x0002, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);

                            if (!(val & 0x4) && (gus->jumper & 0x4))
                                gameport_remap(gus->gameport, 0x0);
                            else if ((val & 0x4) && !(gus->jumper & 0x4))
                                gameport_remap(gus->gameport, 0x201);
                        } else if ((gus->type == GUS_EXTREME) || (gus->type == GUS_VIPERMAX)) {
                            if (!(val & 0x4) && (gus->jumper & 0x4))
                                gameport_remap(gus->gameport, 0x0);
                            else if ((val & 0x4) && !(gus->jumper & 0x4))
                                gameport_remap(gus->gameport, 0x201);
                        }

                        gus->jumper = val;
                    } else if (gus->type == GUS_INTERWAVE) {
                        /* two bits that read back; the ports themselves
                           are Plug and Play's */
                        gus->jumper = val & 0x06;
                    }
                    break;

                default:
                    break;
            }
            break;

        case 0x206:
            gus_emu_flag(gus, 0x08, 0x20);
            break;
        case 0x20a:
            gus->sb_2xa = val;
            break;
        case 0x20c:
            gus_emu_flag(gus, 0x10, 0x20);
            fallthrough;
        case 0x20d:
            gus->sb_2xc = val;
            break;
        case 0x20e:
            gus->sb_2xe = val;
            break;
        case 0x20f:
            if (gus->type > GUS_CLASSIC)
               gus->reg_ctrl = val;
            break;
        case 0x306:
            if (gus->type == GUS_CLASSIC_37) {
                mixer_ch = (ics2101->addr >> 3) & 0x7; /* current attenuator */
                mixer_lr = ics2101->addr & 1; /* left or right channel */
                switch (ics2101->addr & 0x6) {
                    case 0: /* Set control */
                        ics2101->channels[mixer_ch].ctrl[mixer_lr] = val & 0xF;
                        if ((mixer_lr == 0) && (val & 0xC)) /* copy to right channel if not normal mode */
                            ics2101->channels[mixer_ch].ctrl[1] = val & 0xF;
                        break;
                    case 2: /* Set attenuator */
                        switch (ics2101->channels[mixer_ch].ctrl[mixer_lr] & 0xC) {
                            case 0: /* Normal mode */
                                ics2101->channels[mixer_ch].level[mixer_lr] = ics2101_att[val & 0x7F];
                                break;
                            case 4: /* Stereo mode */
                                ics2101->channels[mixer_ch].level[0] = ics2101_att[val & 0x7F];
                                ics2101->channels[mixer_ch].level[1] = ics2101_att[val & 0x7F];
                                break;
                            case 8: /* Balance/Pan mode */
                                ics2101->channels[mixer_ch].level[0] = ics2101_att[val & 0x7F] * ics2101_pan[ics2101->channels[mixer_ch].pan + 1];
                                ics2101->channels[mixer_ch].level[1] = ics2101_att[val & 0x7F] * ics2101_pan[16 - ics2101->channels[mixer_ch].pan];
                                break;
                        }
                        break;
                    case 4: /* Set panning */
                        ics2101->channels[mixer_ch].pan = val & 0xF;
                        break;
                    default:
                        break;
                }
                break;
            }
            fallthrough;
        case 0x706:
            if (gus->type == GUS_CLASSIC_37) {
                gus->ics2101.addr = val & 0x3F;
            } else if (gus->type == GUS_MAX) {
                if (gus->dma >= 4)
                    val |= 0x10;
                if (gus->dma2 >= 4)
                    val |= 0x20;
                gus->max_ctrl = (val >> 6) & 1;
                if (val & 0x40) {
                    if ((val & 0xF) != ((gus->cur_codec_addr >> 4) & 0xF)) {
                        csioport = 0x30c | (gus->cur_codec_addr & 0xf0);
                        gus_log(gus->log, "Removing handler for codec on addr %04X\n", csioport);
                        io_removehandler(csioport, 4,
                                         ad1848_read, NULL, NULL,
                                         ad1848_write, NULL, NULL, &gus->ad1848);
                        csioport = 0x30c | ((val & 0xf) << 4);
                        gus->cur_codec_addr = csioport;
                        gus_log(gus->log, "Setting handler for codec on addr %04X\n", csioport);
                        io_sethandler(csioport, 4,
                                      ad1848_read, NULL, NULL,
                                      ad1848_write, NULL, NULL, &gus->ad1848);
                    }
                }
            }
            break;

        default:
            break;
    }
}

/* What the selected voice's register reads as (indices 80h to 8Eh), as the
   word of which 3X5 gives the upper byte and 3X4 the lower one. An 8-bit
   register is the upper byte.

   The GF1's read bus is high where a register has no bit (gf1.v, LPC-GUS;
   a real GUS, board 3.7, reads the same): the three upper bits of the
   address registers, the five lowest of the start and end addresses, bit 0
   of the frequency, the four lowest of the volume, the upper four of the
   pan position, the lower byte of an 8-bit register. The number of active
   voices reads E0h with the five bits that were written, also below 14.

   A real UltraSound PnP reads 0 in such bits. Its address registers have
   13 bits in the GF1 mode and 15 in the enhanced mode, its frequency
   bit 0 in the enhanced mode only, its volume all 16 bits, its pan
   register is the right offset (12 bits), and the number of active voices
   reads C0h with the five bits written; its lower byte there is the byte
   last written to 3X4. */
static int
gus_voice_reg_read(const gus_t *gus, uint16_t *word)
{
    const int      v    = gus->voice;
    const int      iw   = (gus->type == GUS_INTERWAVE);
    const uint16_t none = iw ? 0x0000 : 0xffff; /* the bits that are not there */
    const uint16_t high = (iw && gus->iw_enhanced) ? 0x7fff : 0x1fff;

    switch (gus->global) {
        case 0x80: /*Voice control*/
            *word = ((gus->ctrl[v] | (gus->waveirqs[v] ? 0x80 : 0)) << 8) | (none & 0x00ff);
            break;
        case 0x81: /*Frequency control*/
            *word = iw ? (gus->iw_enhanced ? gus->freq[v] : (gus->freq[v] & 0xfffe)) : (gus->freq[v] | 0x0001);
            break;
        case 0x82: /*Start addr high*/
            *word = ((gus->start[v] >> 16) & high) | (none & ~high);
            break;
        case 0x83: /*Start addr low*/
            *word = (gus->start[v] & 0xffe0) | (none & 0x001f);
            break;
        case 0x84: /*End addr high*/
            *word = ((gus->end[v] >> 16) & high) | (none & ~high);
            break;
        case 0x85: /*End addr low*/
            *word = (gus->end[v] & 0xffe0) | (none & 0x001f);
            break;
        case 0x86: /*Ramp frequency*/
            *word = (gus->rrate[v] << 8) | (none & 0x00ff);
            break;
        case 0x87: /*Ramp start*/
            *word = (((gus->rstart[v] >> 14) & 0xff) << 8) | (none & 0x00ff);
            break;
        case 0x88: /*Ramp end*/
            *word = (((gus->rend[v] >> 14) & 0xff) << 8) | (none & 0x00ff);
            break;
        case 0x89: /*Current volume*/
            *word = iw ? ((gus->rcur[v] >> 6) & 0xffff) : (((gus->rcur[v] >> 6) & 0xfff0) | 0x000f);
            break;
        case 0x8a: /*Current addr high*/
            *word = ((gus->cur[v] >> 16) & high) | (none & ~high);
            break;
        case 0x8b: /*Current addr low*/
            *word = gus->cur[v] & 0xffff;
            break;
        case 0x8c: /*Pan*/
            *word = iw ? (gus->r_offset[v] & 0xfff0) : (((0xf0 | (gus->pan_r[v] & 0x0f)) << 8) | 0x00ff);
            break;
        case 0x8d: /*Ramp control*/
            *word = ((gus->rctrl[v] | (gus->rampirqs[v] ? 0x80 : 0)) << 8) | (none & 0x00ff);
            break;
        case 0x8e: /*Active voices*/
            *word = iw ? (((0xc0 | (gus->gus_avoice & 0x1f)) << 8) | gus->data_lo) : (((0xe0 | (gus->gus_avoice & 0x1f)) << 8) | 0x00ff);
            break;
        default:
            return 0;
    }

    return 1;
}

uint8_t
gus_read(uint16_t addr, void *priv)
{
    gus_t   *gus = (gus_t *) priv;
    uint8_t  val = 0xff;
    uint16_t port;
    uint16_t word;

    if ((addr == 0x388) || (addr == 0x389))
        port = addr;
    else
        port = addr & 0xf0f;

    /* InterWave can swap the MIDI control/status and MIDI TX/RX ports */
    if (gus->type == GUS_INTERWAVE && (gus->iveri & 0x02) && (port == 0x300 || port == 0x301))
        port ^= 0x001;

    switch (port) {
        case 0x300: /*MIDI status*/
            val = gus->midi_status;
            break;

        case 0x301: /*MIDI data*/
            /* The byte received last stays in the register. */
            if (gus->uart_in && (gus->midi_data == 0xaa) && (gus->midi_ctrl & MIDI_CTRL_RECEIVE)) /*Handle master reset*/
                val = gus->midi_data;
            else {
                if (gus->uart_in && (gus->midi_r != gus->midi_w)) {
                    gus->midi_rx = gus->midi_queue[gus->midi_r];
                    gus->midi_r++;
                    gus->midi_r &= 63;
                    if (gus->midi_used > 0)
                        gus->midi_used--;
                }
                val = gus->midi_rx;
            }
            /* A read takes the byte that waits, and the next looped one moves
               up. The overrun bit of a GF1 goes with the read after that one
               (a real UltraSound, board 3.7), the InterWave's with any read
               (InterWave programmer's guide, "GMSR"). */
            if (gus->midi_status & MIDI_INT_RECEIVE) {
                if (gus->type == GUS_INTERWAVE)
                    gus->midi_status &= ~MIDI_INT_OVERRUN;
                if (gus->midi_loop_used > 0) {
                    gus->midi_rx = gus->midi_loop[0];
                    gus->midi_loop_used--;
                    memmove(gus->midi_loop, &gus->midi_loop[1], gus->midi_loop_used);
                } else
                    gus->midi_status &= ~MIDI_INT_RECEIVE;
            } else
                gus->midi_status &= ~MIDI_INT_OVERRUN;
            gus_midi_update_int_status(gus);
            break;

        case 0x200:
            /* The InterWave's mix control register reads back, without
               its bit 7: a real UltraSound PnP reads 0Ch after IWINIT,
               and 7Fh with FFh written. */
            val = (gus->type == GUS_INTERWAVE) ? (gus->latch_enable & 0x7f) : 0;
            gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
            return val;

        case 0x206: /*IRQ status*/
            val = gus->irqstatus & ~0x10;
            /* Handling for undocumented NMI status bit, needed by SBOS: an
               emulation flag is up (they only come up with their enables) */
            if (gus->ad_status & 0x19)
                val |= 0x10;
            /* Ensure the DMA TC bit *is* set if the ADC caused an IRQ */
            if (gus->adc_irq)
                val |= 0x80;
            /* DMA Terminal Count bit is inhibited if DMA Control bit 5 is cleared */
            if ((!(gus->dmactrl & 0x20)) && (!(gus->adc_ctrl & 0x20)))
                val &= 0x7f;
            gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
            return val;

        case 0x20F:
            /* Bit 1 is the enable of the IRQ and DMA lines (2x0 bit 3), above
               it are the flags; the InterWave's bit 0 reads 1. A real
               UltraSound (board 3.7) reads 02h at rest, an UltraSound PnP
               03h. */
            if ((gus->type == GUS_INTERWAVE) && (gus->iveri & 0x08))
                val = gus->reg_ctrl; /* register read mode (5Bh bit 3) */
            else if (gus->type > GUS_CLASSIC)
                val = gus->usrr | ((gus->type == GUS_INTERWAVE) ? 0x01 : 0x00) | ((gus->latch_enable & 0x08) ? 0x02 : 0x00);
            else
                val = 0xff;
            break;

        case 0x302:
            gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, gus->voice);
            /* with the InterWave's auto-increment bit in its enhanced mode */
            if ((gus->type == GUS_INTERWAVE) && gus->iw_enhanced && gus->voice_autoinc)
                return gus->voice | 0x80;
            return gus->voice;

        case 0x303:
            gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, gus->global);
            return gus->global;

        case 0x304: /*Global low*/
            if (gus_voice_reg_read(gus, &word)) {
                gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, word & 0xff);
                return word & 0xff;
            }
            switch (gus->global) {
                case 0x8F: /*IRQ status*/
                    /* the register is the upper byte (3X5), and reading
                       that one takes the IRQ */
                    return (gus->type == GUS_INTERWAVE) ? 0x00 : 0xff;

                case 0x91: /* Synthesizer Effects Address High */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->effects_addr[gus->voice] >> 16;
                    break;
                case 0x92: /* Synthesizer Effects Address Low */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->effects_addr[gus->voice] & 0xFF;
                    break;
                case 0x93: /* Synthesizer Left Offset */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->l_offset[gus->voice] & 0xFF);
                    break;
                case 0x96: /* Synthesizer Effects Volume */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->effects_vol[gus->voice] & 0xFF);
                    break;
                case 0x9a: /* Synthesizer LFO Base Address */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->lfo_base & 0xFF);
                    break;
                case 0x9b: /* Synthesizer Right Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->r_offset_final[gus->voice] & 0xFF);
                    break;
                case 0x9c: /* Synthesizer Left Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->l_offset_final[gus->voice] & 0xFF);
                    break;
                case 0x9d: /* Synthesizer Effects Volume Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->effects_vol_final[gus->voice] & 0xFF);
                    break;

                case 0x9F: /* IRQ Status Read */
                    val = gus->irqstatus2;
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
                    return val;

                case 0x4c: /*Reset*/
                case 0xcc:
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, gus->reset);
                    return gus->reset;

                case 0x51: /* LMC 16-bit access */
                    if (gus->type == GUS_INTERWAVE) {
                        uint32_t addr16 = gus->addr & 0xfffffe;

                        if (gus->lmc_ctrl & 0x02)
                            val = (addr16 < gus->gus_end_rom) ? gus->rom[addr16] : 0;
                        else {
                            addr16 = gus_ram_at(gus, addr16);
                            val    = (addr16 < gus->gus_end_ram) ? gus->ram[addr16] : 0;
                        }
                    } else
                        val = 0;
                    return val;

                case 0x52: /* LMC Configuration */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->lmc_dma_conf & 0xff;
                    } else
                        val = 0;
                    return val;

                case 0x00:
                case 0x01:
                case 0x02:
                case 0x03:
                case 0x04:
                case 0x05:
                case 0x06:
                case 0x07:
                case 0x08:
                case 0x09:
                case 0x0a:
                case 0x0b:
                case 0x0c:
                case 0x0d:
                case 0x0f:
                    /* A write index: the GF1 does not drive the bus. A
                       real UltraSound PnP gives the index itself, in both
                       bytes, but for 0Eh: the number of active voices, as
                       at 8Eh. */
                    val = (gus->type == GUS_INTERWAVE) ? gus->global : 0xff;
                    break;

                case 0x0e:
                    val = (gus->type == GUS_INTERWAVE) ? gus->data_lo : 0xff;
                    break;

                default:
                    if (gus->type == GUS_INTERWAVE)
                        val = gus_iw_global_read(gus, val) & 0xff;
                    break;
            }
            break;
        case 0x305: /*Global high*/
            if (gus_voice_reg_read(gus, &word)) {
                gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, word >> 8);
                return word >> 8;
            }
            switch (gus->global) {
                case 0x8F: /*IRQ status*/
                    val = gus->irqstatus2;
                    gus_voice_irq_ack(gus);
                    gus_update_int_status(gus);
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
                    return val;

                case 0x90: /* Synthesizer Upper Address */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->synth_upper[gus->voice];
                    break;
                case 0x91: /* Synthesizer Effects Address High */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->effects_addr[gus->voice] >> 24) & 0x7f;
                    break;
                case 0x92: /* Synthesizer Effects Address Low */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->effects_addr[gus->voice] >> 8;
                    break;
                case 0x93: /* Synthesizer Left Offset */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->l_offset[gus->voice] & 0xFF00) >> 8;
                    break;
                case 0x94: /* Synthesizer Effects Output Accumulator Select */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->effects_accum[gus->voice];
                    break;
                case 0x95: /* Synthesizer Mode */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->synth_mode[gus->voice];
                    break;
                case 0x96: /* Synthesizer Effects Volume */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->effects_vol[gus->voice] & 0xFF00) >> 8;
                    break;
                case 0x97: /* Synthesizer Frequency LFO */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->iw_enhanced ? gus->lfo_freq[gus->voice] : 0x00;
                    break;
                case 0x98: /* Synthesizer Volume LFO */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->iw_enhanced ? gus->lfo_vol[gus->voice] : 0x00;
                    break;
                case 0x99: /* Synthesizer Global Mode */
                    if (gus->type == GUS_INTERWAVE)
                        return gus->synth_global;
                    break;
                case 0x9a: /* Synthesizer LFO Base Address */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->lfo_base & 0xFF00) >> 8;
                    break;
                case 0x9b: /* Synthesizer Right Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->r_offset_final[gus->voice] & 0xFF00) >> 8;
                    break;
                case 0x9c: /* Synthesizer Left Offset Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->l_offset_final[gus->voice] & 0xFF00) >> 8;
                    break;
                case 0x9d: /* Synthesizer Effects Volume Final Value */
                    if (gus->type == GUS_INTERWAVE)
                        return (gus->effects_vol_final[gus->voice] & 0xFF00) >> 8;
                    break;

                case 0x9F: /* IRQ Status Read */
                    val = gus->irqstatus2;
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
                    return val;

                case 0x41: /*DMA control*/
                    val = gus->dmactrl | ((gus->irqstatus & 0x80) ? 0x40 : 0);
                    if (gus->type == GUS_INTERWAVE)
                        val = (val & ~0x04) | ((gus->dma >= 4) ? 0x04 : 0x00);
                    gus->irqstatus &= ~0x80;
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
                    return val;
                case 0x45: /*Timer control*/
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, gus->tctrl);
                    return gus->tctrl;
                case 0x49: /*ADC Sampling control*/
                    /* Bit 6 is the end of a sampling transfer, and the
                       read takes that one. The end of an upload is
                       41h's: a real UltraSound PnP reads 00h here with
                       an upload's end standing, 2x6 stays 80h, and 41h
                       then reads its bit 6 (gf1.v: only a read of 41h
                       acknowledges it). */
                    val = gus->adc_ctrl | (gus->adc_irq ? 0x40 : 0);
                    if (gus->adc_irq)
                        gus->irqstatus &= ~0x80;
                    gus->adc_irq = 0;
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
                    return val;

                case 0x4B: /*Joystick trim DAC*/
                    /* the InterWave's has five bits, and bit 6 reads set */
                    val = (gus->type == GUS_INTERWAVE) ? ((gus->joy_trim & 0x1f) | 0x40) : gus->joy_trim;
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);
                    return val;

                case 0x4c: /*Reset*/
                case 0xcc:
                    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, gus->reset);
                    return gus->reset;

                case 0x50: /* LMC DMA Start Address High */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->lmc_dma_high;
                    } else
                        val = 0;
                    return val;

                case 0x51: /* LMC 16-bit access */
                    if (gus->type == GUS_INTERWAVE) {
                        uint32_t addr16 = gus->addr | 1;

                        if (gus->lmc_ctrl & 0x02)
                            val = (addr16 < gus->gus_end_rom) ? gus->rom[addr16] : 0;
                        else {
                            addr16 = gus_ram_at(gus, addr16);
                            val    = (addr16 < gus->gus_end_ram) ? gus->ram[addr16] : 0;
                        }
                        if (gus->lmc_ctrl & 1)
                            gus->addr += 2;
                        gus->addr &= 0xffffff;
                    } else
                        val = 0;
                    return val;

                case 0x52: /* LMC Configuration */
                    if (gus->type == GUS_INTERWAVE) {
                        val = (gus->lmc_dma_conf & 0xff00) >> 8;
                    } else
                        val = 0;
                    return val;

                case 0x53: /* LMC Control */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->lmc_ctrl;
                    } else
                        val = 0;
                    return val;

                case 0x59: /* Compatibility */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->compat;
                    } else
                        val = 0;
                    return val;

                case 0x5a: /* Decode Control */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->dec_ctrl;
                    } else
                        val = 0;
                    return val;

                case 0x5b: /* Version Number */
                    if (gus->type == GUS_INTERWAVE)
                        val = (gus->iveri & 0x0f) | gus->iw_rev;
                    else
                        val = 0;
                    return val;

                case 0x5c: /* MPU-401 Emulation Control A */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->mpu401a;
                    } else
                        val = 0;
                    return val;

                case 0x5d: /* MPU-401 Emulation Control B */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->mpu401b;
                    } else
                        val = 0;
                    return val;

                case 0x60: /* Emulation IRQ */
                    if (gus->type == GUS_INTERWAVE) {
                        val = gus->emuirq;
                    } else
                        val = 0;
                    return val;

                case 0x00:
                case 0x01:
                case 0x02:
                case 0x03:
                case 0x04:
                case 0x05:
                case 0x06:
                case 0x07:
                case 0x08:
                case 0x09:
                case 0x0a:
                case 0x0b:
                case 0x0c:
                case 0x0d:
                case 0x0f:
                    val = (gus->type == GUS_INTERWAVE) ? gus->global : 0xff;
                    break;

                case 0x0e:
                    if (gus->type == GUS_INTERWAVE)
                        val = 0xc0 | (gus->gus_avoice & 0x1f);
                    else
                        val = 0xff;
                    break;

                default:
                    if (gus->type == GUS_INTERWAVE)
                        val = gus_iw_global_read(gus, val << 8) >> 8;
                    break;
            }
            break;
        case 0x306:
        case 0x706:
            if (gus->type == GUS_CLASSIC_37)
                val = 0x06; /* 3.7x - mixer, no reverse channels bug */
            else if (gus->type == GUS_MAX)
                val = 0x0a; /* GUS MAX */
            else if (gus->type == GUS_ACE)
                val = 0x30; /* GUS ACE */
            else if (gus->type == GUS_VIPERMAX)
                val = 0x50; /* Synergy Vipermax */
            else if (gus->type == GUS_EXTREME)
                val = 0x50; /* GUS Extreme */
            else
                val = 0xff; /* Pre 3.7 - no mixer */
            break;

        case 0x307: /*DRAM access*/
        {
            uint32_t addr8 = gus->addr;

            if ((gus->type == GUS_INTERWAVE) && (gus->lmc_ctrl & 0x02))
                val = (addr8 < gus->gus_end_rom) ? gus->rom[addr8] : 0;
            else {
                addr8 = gus_ram_at(gus, addr8);
                val   = (addr8 < gus->gus_end_ram) ? gus->ram[addr8] : 0;
            }
            if (gus->lmc_ctrl & 1)
                gus->addr++;
            if (gus->type == GUS_INTERWAVE && gus->lmc_ctrl & 0x02)
                gus_log(gus->log, "GUS ROM read: port = %04X, val = %02X, gus_addr = %08X\n", addr, val, gus->addr);
            else
                gus_log(gus->log, "GUS read: port = %04X, val = %02X, gus_addr = %08X\n", addr, val, gus->addr);
            return val;
        }
        case 0x309:
            gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, 0);
            return 0;

        case 0x20b:
            if (gus->type > GUS_CLASSIC) {
                switch (gus->reg_ctrl & 0x07) {
                    case 0:
                        if (gus->latch_enable & 0x40)
                            val = gus->irq_ctrl;
                        else
                            val = gus->dma_ctrl;
                        break;
                    case 1:
                        val = gus->gp1_in;
                        break;
                    case 2:
                        val = gus->gp2_in;
                        break;
                    case 3:
                        val = gus->gp1_addr;
                        break;
                    case 4:
                        val = gus->gp2_addr;
                        break;
                    case 6:
                        val = gus->jumper;

                    default:
                        break;
                }
            }
            break;

        case 0x20c:
            val = gus->sb_2xc;
            /* A flip-flop turns over with every read, and with 2xF bit 5 it
               is what bit 7 reads. What was written stays, and writes do
               not turn it (a real UltraSound PnP and a real UltraSound,
               board 3.7). */
            gus->sb_2xc_toggle ^= 0x80;
            if (gus->reg_ctrl & 0x20)
                val = (val & 0x7f) | gus->sb_2xc_toggle;
            break;
        case 0x20e:
            /* The read's own interrupt: 2xF bit 7 is all it needs. On the
               GF1 boards with that port a read without the bit takes the
               interrupt away again (gus_emu_irq_level()). */
            if ((gus->type > GUS_CLASSIC) && (gus->reg_ctrl & 0x80)) {
                gus->usrr |= 0x80;
                gus_emu_irq(gus);
            } else if ((gus->type > GUS_CLASSIC) && (gus->type != GUS_INTERWAVE) && (gus->usrr & 0x80)) {
                gus->usrr &= ~0x80;
                gus_update_int_status(gus);
            }
            gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, gus->sb_2xe);
            return gus->sb_2xe;

        case 0x388:
            if (((gus->type == GUS_ACE) && !device_get_config_int("adlib_ports")) || (gus->type == GUS_EXTREME) || (gus->type == GUS_VIPERMAX))
                break;
            fallthrough;
        case 0x208:
            if (gus->tctrl & GUS_TIMER_CTRL_AUTO)
                val = gus->sb_2xa;
            else {
                val = gus->ad_status & ~(gus->ad_timer_ctrl & 0x60);
                if (val & 0x60)
                    val |= 0x80;
            }
            break;

        case 0x389:
            if (((gus->type == GUS_ACE) && !device_get_config_int("adlib_ports")) || (gus->type == GUS_EXTREME) || (gus->type == GUS_VIPERMAX))
                break;
            fallthrough;
        case 0x209:
            /* the read takes the GF1's data flag and its interrupt away; the
               InterWave's stays until 45h bit 1 is cleared */
            if ((gus->type != GUS_INTERWAVE) && (gus->ad_status & 0x01)) {
                gus->ad_status &= ~0x01;
                gus_update_int_status(gus);
            }
#ifdef OLD_NMI_BEHAVIOR
            nmi = 0;
#endif /* OLD_NMI_BEHAVIOR */
            val = gus->ad_data;
            /* the InterWave's register read mode (5Bh bit 3): the timers'
               control bits as they were written */
            if ((gus->type == GUS_INTERWAVE) && (gus->iveri & 0x08))
                val = gus->ad_timer_ctrl;
            break;

        case 0x20A:
            val = gus->adcommand;
            break;

        default:
            break;
    }

    gus_log(gus->log, "GUS read: port = %04X, val = %02X\n", addr, val);

    return val;
}

/* A tick of timer 1's clock; timer 2 counts every fourth. Both chips divide
   their own clock for the nominal 80 us. The GF1 divides its 9.8784 MHz by
   790 (gf1.v): 79.97 us, and 319.9 us for timer 2 (a real UltraSound, board
   3.7: 79.97 and 319.87 us). The InterWave divides its 16.9344 MHz by 1344
   (InterWave programmer's guide, "UAT1I"): 79.37 and 317.5 us (a real
   UltraSound PnP: 79.38 and 317.51 us). */
static uint64_t
gus_timer_tick(const gus_t *gus)
{
    if (gus->type == GUS_INTERWAVE)
        return (uint64_t) ((double) TIMER_USEC * (1344.0 / 16.9344));

    return (uint64_t) ((double) TIMER_USEC * (790.0 / 9.8784));
}

void
gus_poll_timer_1(void *priv)
{
    gus_t *gus = (gus_t *) priv;

    /* A tick of the timer's clock. Started (2x9 bit 0), the timer counts and
       takes its count again when it runs past FFh; not started, it takes the
       count on every tick. So a count written less than a tick before the
       start is not in the timer yet, and a timer that was stopped starts
       over. A real UltraSound (board 3.7), and the InterWave programmer's
       guide ("UADR", "UAT1I"). */
    timer_advance_u64(&gus->timer_1, gus_timer_tick(gus));
    if (gus->t1on) {
        gus->t1++;
        if (gus->t1 > 0xFF) {
            gus->t1 = gus->t1l;
            gus->ad_status |= 0x40;
            if (gus->tctrl & 4) {
                gus->ad_status |= 0x04;
                gus->irqstatus |= 0x04;
            }
        }
    } else
        gus->t1 = gus->t1l;
    if (gus->irqnext) {
        gus->irqnext = 0;
        gus->irqstatus |= 0x80;
    }

    gus_midi_update_int_status(gus);
    gus_update_int_status(gus);
}

void
gus_poll_timer_2(void *priv)
{
    gus_t *gus = (gus_t *) priv;

    timer_advance_u64(&gus->timer_2, 4 * gus_timer_tick(gus));
    if (gus->t2on) {
        gus->t2++;
        if (gus->t2 > 0xFF) {
            gus->t2 = gus->t2l;
            gus->ad_status |= 0x20;
            if (gus->tctrl & 8) {
                gus->ad_status |= 0x02;
                gus->irqstatus |= 0x08;
            }
        }
    } else
        gus->t2 = gus->t2l;
    if (gus->irqnext) {
        gus->irqnext = 0;
        gus->irqstatus |= 0x80;
    }
    gus_update_int_status(gus);
}

/* A finished frame, which lasted latch timer units, for the source. */
static void
gus_frame_put(gus_t *gus, const int32_t l, const int32_t r, const uint64_t latch)
{
    if ((gus->frame_wr - gus->frame_rd) >= GUS_FRAME_FIFO)
        gus->frame_rd++;

    gus->frame_fifo[gus->frame_wr % GUS_FRAME_FIFO].l     = (float) l;
    gus->frame_fifo[gus->frame_wr % GUS_FRAME_FIFO].r     = (float) r;
    gus->frame_fifo[gus->frame_wr % GUS_FRAME_FIFO].latch = latch;
    gus->frame_wr++;
}

/* The source's next sample, one period of src_latch timer units after the
   last one. The source reads the frames SOUND_RESAMPLE_TAPS / 2 frames behind
   the newest one, each for as long as it lasted: at the GF1's own 44.1 kHz it
   gets them as they are, at a lower rate (more than 14 voices) what lies
   between them, through a windowed sinc. */
static void
gus_frame_get(gus_t *gus, const uint64_t src_latch, double *l, double *r)
{
    const int mid   = (SOUND_RESAMPLE_TAPS / 2) - 1;
    uint64_t  latch = gus->frame_hist_latch[gus->frame_hpos + mid];
    double    phase;

    if (latch == 0)
        latch = src_latch;
    phase = gus->frame_phase + ((double) src_latch / (double) latch);

    while (phase >= 1.0) {
        uint64_t next;

        if (gus->frame_rd == gus->frame_wr) {
            /* The frame that would come in is not made yet (the two timers
               can be due at the same moment): the last sample once more. */
            phase = gus->frame_phase;
            break;
        }

        /* the frame before this one is the newest in the history */
        const float last_l = gus->frame_hist[0][gus->frame_hpos + SOUND_RESAMPLE_TAPS - 1];
        const float last_r = gus->frame_hist[1][gus->frame_hpos + SOUND_RESAMPLE_TAPS - 1];

        gus->frame_hist[0][gus->frame_hpos] = gus->frame_hist[0][gus->frame_hpos + SOUND_RESAMPLE_TAPS] = gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].l;
        gus->frame_hist[1][gus->frame_hpos] = gus->frame_hist[1][gus->frame_hpos + SOUND_RESAMPLE_TAPS] = gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].r;
        gus->frame_hist_latch[gus->frame_hpos] = gus->frame_hist_latch[gus->frame_hpos + SOUND_RESAMPLE_TAPS] = gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].latch;
        if ((gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].l == last_l) && (gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].r == last_r))
            gus->frame_same++;
        else
            gus->frame_same = 0;
        gus->frame_rd++;
        gus->frame_hpos = (gus->frame_hpos + 1) % SOUND_RESAMPLE_TAPS;

        /* What is left of the step is that much of the next frame, which can
           be of another length. */
        next = gus->frame_hist_latch[gus->frame_hpos + mid];
        if (next == 0)
            next = src_latch;
        phase = ((phase - 1.0) * (double) latch) / (double) next;
        latch = next;

        /* While the level stands (silence, or what stopped voices hold) the
           source goes back onto the frames themselves, where they are as long
           as its samples, and lets go of frames of that level that have piled
           up. */
        if (gus->frame_same >= SOUND_RESAMPLE_TAPS) {
            if (latch == src_latch)
                phase = 0.0;
            if (((gus->frame_wr - gus->frame_rd) > 1) && (gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].l == last_l) && (gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].r == last_r))
                gus->frame_rd++;
        }
    }
    gus->frame_phase = phase;

    if ((phase == 0.0) && (latch == src_latch)) {
        *l = (double) gus->frame_hist[0][gus->frame_hpos + mid];
        *r = (double) gus->frame_hist[1][gus->frame_hpos + mid];
    } else {
        *l = (double) sound_resample_at(&gus->frame_hist[0][gus->frame_hpos], phase);
        *r = (double) sound_resample_at(&gus->frame_hist[1][gus->frame_hpos], phase);
    }
}

/* What a card with a GF1 puts out between its DAC and its mixer, as a real
   UltraSound (board 3.7) does it: the DAC holds each word for the length of
   its frame, and a low-pass follows that does not move with the frame rate.
   Measured with sines at 14, 20, 28 and 32 voices, it is 0.6 dB down at
   4.8 kHz, 2.2 dB at 9.6 kHz, 5.0 dB at 15.2 kHz and 7.2 dB at 19.3 kHz, which
   a second-order low-pass at 16.1 kHz with a Q of 0.53 follows to 0.1 dB. So
   above 14 voices the card puts the images of the held words out, a 1.2 kHz
   tone at 32 voices with images 30 dB under it at 18.1 and 20.5 kHz.

   The source gets that signal at its own rate: every step from one word to
   the next adds the step response of the low-pass, limited to half the
   source's rate, at the time the step happened. */
#define GUS_OUT_HZ    16100.0
#define GUS_OUT_Q     0.53
#define GUS_OUT_AHEAD 24 /* source samples the band limit reaches ahead of a step */
#define GUS_OUT_STEPS 64 /* table entries to the source sample */

/* One row per place of the step between two source samples: the response at
   the GUS_OUT_LEN samples from there on. The last row is the first one a
   sample later. */
static float gus_out_step[GUS_OUT_STEPS + 1][GUS_OUT_LEN];
static int   gus_out_step_ready;

static void
gus_out_init(const double rate)
{
    const int    count = GUS_OUT_LEN * GUS_OUT_STEPS;
    const int    half  = GUS_OUT_AHEAD * GUS_OUT_STEPS;
    const double dt    = 1.0 / (rate * (double) GUS_OUT_STEPS);
    const double w0    = 2.0 * M_PI * GUS_OUT_HZ;
    const double zeta  = 1.0 / (2.0 * GUS_OUT_Q);
    const double wd    = w0 * sqrt(1.0 - (zeta * zeta));
    double      *low   = (double *) calloc(count + 1, sizeof(double));
    double      *band  = (double *) calloc((2 * half) + 1, sizeof(double));
    double       sum   = 0.0;

    if ((low == NULL) || (band == NULL)) {
        free(low);
        free(band);
        return;
    }

    /* the low-pass's answer to a step at time 0 */
    for (int i = 0; i <= count; i++) {
        const double t = (double) i * dt;

        low[i] = 1.0 - (exp(-zeta * w0 * t) * (cos(wd * t) + ((zeta * w0 / wd) * sin(wd * t))));
    }
    /* the band limit: a sinc at half the source's rate under a Blackman window */
    for (int i = 0; i <= (2 * half); i++) {
        const double x = (double) (i - half) / (double) GUS_OUT_STEPS;
        const double w = 0.42 + (0.5 * cos((M_PI * x) / (double) GUS_OUT_AHEAD)) + (0.08 * cos((2.0 * M_PI * x) / (double) GUS_OUT_AHEAD));

        band[i] = ((x == 0.0) ? 1.0 : (sin(M_PI * x) / (M_PI * x))) * w;
        sum += band[i];
    }
    for (int i = 0; i <= count; i++) {
        double acc = 0.0;

        /* the step happened GUS_OUT_AHEAD samples after the table begins */
        for (int j = 0; j <= (2 * half); j++) {
            const int k = i - j;

            if (k >= 0)
                acc += band[j] * low[k];
        }
        if (i < count)
            gus_out_step[i % GUS_OUT_STEPS][i / GUS_OUT_STEPS] = (float) (acc / sum);
        if (!(i % GUS_OUT_STEPS) && (i > 0))
            gus_out_step[GUS_OUT_STEPS][(i / GUS_OUT_STEPS) - 1] = (float) (acc / sum);
    }
    gus_out_step_ready = 1;

    free(low);
    free(band);
}

/* The source's next sample from the frames, one period of src_latch timer
   units after the last one. */
static void
gus_out_get(gus_t *gus, const uint64_t src_latch, double *l, double *r)
{
    /* A frame whose time has come is a step from the word before it: it adds
       its response to the samples from this one on, and belongs to the level
       after them. One that is not made yet starts when it comes. */
    gus->out_next -= 1.0;
    while ((gus->out_next <= 0.0) && (gus->frame_rd != gus->frame_wr)) {
        const float    in_l  = gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].l;
        const float    in_r  = gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].r;
        const uint64_t latch = gus->frame_fifo[gus->frame_rd % GUS_FRAME_FIFO].latch;

        gus->frame_rd++;
        if ((in_l != gus->out_word[0]) || (in_r != gus->out_word[1])) {
            /* how long ago the step was, in table entries */
            const double pos    = -gus->out_next * (double) GUS_OUT_STEPS;
            const int    at     = (int) pos;
            const int    first  = at / GUS_OUT_STEPS;
            const float  part   = (float) (pos - (double) at);
            const float  step_l = in_l - gus->out_word[0];
            const float  step_r = in_r - gus->out_word[1];

            if (first >= GUS_OUT_LEN) {
                gus->out_base[0] += (double) step_l;
                gus->out_base[1] += (double) step_r;
            } else {
                const int count            = GUS_OUT_LEN - first;
                const float *restrict row  = &gus_out_step[at % GUS_OUT_STEPS][first];
                const float *restrict next = &gus_out_step[(at % GUS_OUT_STEPS) + 1][first];
                float *restrict add_l      = &gus->out_add[0][gus->out_at];
                float *restrict add_r      = &gus->out_add[1][gus->out_at];

                for (int i = 0; i < count; i++) {
                    const float step = row[i] + ((next[i] - row[i]) * part);

                    add_l[i] += step_l * step;
                    add_r[i] += step_r * step;
                }
                gus->out_settle[0][gus->out_at + count] += step_l;
                gus->out_settle[1][gus->out_at + count] += step_r;
                if (gus->out_live <= count)
                    gus->out_live = count + 1;
            }
            gus->out_word[0] = in_l;
            gus->out_word[1] = in_r;
        }
        if (latch != gus->out_latch) {
            gus->out_latch = latch;
            gus->out_ratio = (double) latch / (double) src_latch;
        }
        gus->out_next += gus->out_ratio;
    }
    if (gus->out_next < 0.0)
        gus->out_next = 0.0;

    /* no step is on its way: the level is all there is */
    if (!gus->out_live) {
        *l = gus->out_base[0];
        *r = gus->out_base[1];
        return;
    }
    gus->out_live--;

    gus->out_base[0] += (double) gus->out_settle[0][gus->out_at];
    gus->out_base[1] += (double) gus->out_settle[1][gus->out_at];
    *l = gus->out_base[0] + (double) gus->out_add[0][gus->out_at];
    *r = gus->out_base[1] + (double) gus->out_add[1][gus->out_at];

    if (++gus->out_at == GUS_OUT_LEN) {
        for (int side = 0; side < 2; side++) {
            memcpy(gus->out_add[side], &gus->out_add[side][GUS_OUT_LEN], GUS_OUT_LEN * sizeof(float));
            memset(&gus->out_add[side][GUS_OUT_LEN], 0x00, GUS_OUT_LEN * sizeof(float));
            memcpy(gus->out_settle[side], &gus->out_settle[side][GUS_OUT_LEN], GUS_OUT_LEN * sizeof(float));
            memset(&gus->out_settle[side][GUS_OUT_LEN], 0x00, GUS_OUT_LEN * sizeof(float));
        }
        gus->out_at = 0;
    }
}

/* The output of a card with a GF1 is coupled through capacitors, which take
   a standing level away: a real UltraSound (board 3.7) into a line input is
   0.9 dB down at 20 Hz, 2.2 dB at 13 Hz and 4.4 dB at 9 Hz. A first-order
   low-cut at 10 Hz stands for that here. What stopped voices hold fades
   within a tenth of a second, as it does at the card's output. A real
   UltraSound PnP reaches lower: 0.1 dB down at 20 Hz, 0.4 dB at 13 Hz,
   1.1 dB at 9 Hz and 3.4 dB at 5 Hz, for which a low-cut at 5 Hz stands. */
#define GUS_LOWCUT_HZ    10.0
#define GUS_LOWCUT_IW_HZ 5.0

static double
gus_lowcut(gus_t *gus, const int side, const double in, const double keep)
{
    double out = keep * (gus->lowcut_out[side] + in - gus->lowcut_in[side]);

    /* at rest once what is left is below the DAC's step */
    if ((in == gus->lowcut_in[side]) && (fabs(out) < 0.25))
        out = 0.0;
    gus->lowcut_in[side]  = in;
    gus->lowcut_out[side] = out;

    return out;
}

/* The source runs at 44.1 kHz (gus_update_samp_rate()). */
static void
gus_update(gus_t *gus)
{
    const double rate = (double) sound_source_get_rate(gus->src_snd);
    const int    card = (gus->type != GUS_INTERWAVE) && !gus->dac_direct;

    if (card && !gus_out_step_ready)
        gus_out_init(rate);
    /* what follows from the source's rate and the timer's unit is kept between calls */
    if ((rate != gus->src_rate) || (TIMER_USEC != gus->src_usec)) {
        gus->src_rate    = rate;
        gus->src_usec    = TIMER_USEC;
        gus->src_latch   = (uint64_t) ((double) TIMER_USEC * (1000000.0 / rate));
        gus->lowcut_keep = exp((-2.0 * M_PI * ((gus->type == GUS_INTERWAVE) ? GUS_LOWCUT_IW_HZ : GUS_LOWCUT_HZ)) / rate);
        gus->out_latch   = 0;
    }

    for (; gus->pos < SOUND_CLOCK(gus->clock, sound_pos_global); gus->pos++) {
        double l;
        double r;

        if (card) {
            gus_out_get(gus, gus->src_latch, &l, &r);
            /* at rest: the level stands and the low-cut has let it go */
            if ((l == gus->lowcut_in[0]) && (r == gus->lowcut_in[1]) && (gus->lowcut_out[0] == 0.0) && (gus->lowcut_out[1] == 0.0)) {
                gus->buffer[0][gus->pos] = 0;
                gus->buffer[1][gus->pos] = 0;
                continue;
            }
            l = gus_lowcut(gus, 0, l, gus->lowcut_keep);
            r = gus_lowcut(gus, 1, r, gus->lowcut_keep);
        } else {
            gus_frame_get(gus, gus->src_latch, &l, &r);
            if ((gus->type == GUS_INTERWAVE) && !gus->dac_direct) {
                l = gus_lowcut(gus, 0, l, gus->lowcut_keep);
                r = gus_lowcut(gus, 1, r, gus->lowcut_keep);
            }
        }

        if (l < -32768.0)
            gus->buffer[0][gus->pos] = -32768;
        else if (l > 32767.0)
            gus->buffer[0][gus->pos] = 32767;
        else
            gus->buffer[0][gus->pos] = (int16_t) lrint(l);
        if (r < -32768.0)
            gus->buffer[1][gus->pos] = -32768;
        else if (r > 32767.0)
            gus->buffer[1][gus->pos] = 32767;
        else
            gus->buffer[1][gus->pos] = (int16_t) lrint(r);
    }
}

static int16_t
iw_process_mulaw(uint8_t byte)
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

/* A 16-bit sample: the low byte comes first. */
static int16_t
gus_sample16(const uint8_t *mem, const uint32_t addr, const uint32_t mask)
{
    return (int16_t) (mem[addr & mask] | (mem[(addr + 1) & mask] << 8));
}

/* What each pan position takes off the GF1's 12-bit volume (256 steps to the
   octave); position 15 leaves volume 0. The values of the chip's ROM, from
   nukeykt's gf1.v (LPC-GUS), which was traced from a die shot of the GF1.
   Position 5 is 144 there; a real UltraSound (board 3.7) plays it 160 down,
   and the other fourteen as listed. */
static const uint16_t gus_gf1_pan_att[16] = {
    0, 32, 64, 96, 128, 160, 192, 224, 256, 336, 400, 480, 608, 736, 1024, 4096
};

static int32_t
gus_gf1_sample(const gus_t *gus, uint32_t addr, const int wide)
{
    if (wide) {
        /* a 16-bit voice counts in words inside its 256 KB bank */
        addr = (addr & 0xc0000) | ((addr << 1) & 0x3fffe);
        if ((addr + 1) >= gus->gus_end_ram)
            return 0;
        return (int16_t) (gus->ram[addr] | (gus->ram[addr + 1] << 8));
    }

    addr &= 0xfffff;
    if (addr >= gus->gus_end_ram)
        return 0;
    return (int16_t) (gus->ram[addr] << 8);
}

/* The volume is a 4-bit exponent and an 8-bit mantissa. */
static int32_t
gus_vol_scale(const int32_t s, int vol)
{
    if (vol < 0)
        vol = 0;

    return ((s * (256 + (vol & 0xff))) >> 9) >> (15 - (vol >> 8));
}

static int32_t
gus_gf1_scale(const int32_t s, const int vol, const int pan)
{
    return gus_vol_scale(s, vol - gus_gf1_pan_att[pan]);
}

/* What each pan position takes off the InterWave's volume on the left; the
   right side takes the entry of 15 less the position. The values of "Left
   and Right Amplitudes for PAN Values" in the InterWave programmer's guide;
   a real UltraSound PnP plays all sixteen positions within 0.02 dB of them
   (the middle ones 2.2 and 2.8 dB down, where the GF1 has 5 and 6 dB). */
static const uint16_t gus_iw_pan_att[16] = {
    0, 13, 26, 41, 57, 75, 94, 116, 141, 169, 203, 244, 297, 372, 500, 4095
};

/* A sample of an InterWave voice, as 16 bits: from the card's memory or
   from its ROM (15h bit 7); 8 bits, 8 bits of mu-law (15h bit 6) or 16
   bits. The mode register's bits count in the GF1 mode too
   (gus_iw_gf1_mode()). */
static int32_t
gus_iw_sample(const gus_t *gus, const int d, uint32_t addr)
{
    const int      rom = !!(gus->synth_mode[d] & 0x80);
    const uint8_t *mem = rom ? gus->rom : gus->ram;
    const uint32_t end = rom ? gus->gus_end_rom : gus->gus_end_ram;

    if (gus->ctrl[d] & 4) {
        /* a 16-bit voice counts in words: inside its 256 KB bank in the
           GF1 mode */
        addr = gus->iw_enhanced ? ((addr & 0x7fffff) << 1) : ((addr & 0xc0000) | ((addr << 1) & 0x3fffe));
        if (!rom)
            addr = gus_ram_at(gus, addr);
        if ((addr + 1) >= end)
            return 0;
        return gus_sample16(mem, addr, 0xffffffff);
    }

    addr = rom ? (addr & 0xffffff) : gus_ram_at(gus, addr);
    if (addr >= end)
        return 0;
    if (gus->synth_mode[d] & 0x40)
        return iw_process_mulaw(mem[addr]);
    return (int16_t) (mem[addr] << 8);
}

/* The increment of an InterWave voice's address for one frame, in 1/1024 of
   a sample: its frequency, of which the GF1 mode leaves the lowest bit out,
   and the value of its frequency LFO register. The LFO registers count in
   both modes, whether the LFOs run or not: on a real UltraSound PnP a
   voice with 3Fh left in 17h plays 63/1024 higher in the GF1 mode too,
   where the register reads 00h, and one with 3Fh in 18h 5.95 dB louder. */
static int
gus_iw_inc(const gus_t *gus, const int d)
{
    const int inc = (gus->iw_enhanced ? gus->freq[d] : (gus->freq[d] & ~1)) + (int8_t) gus->lfo_freq[d];

    return (inc < 0) ? 0 : inc;
}

/* One step of an InterWave register that moves towards its final value. */
static uint16_t
gus_iw_slew(const uint16_t cur, const uint16_t final)
{
    if ((cur >> 4) > (final >> 4))
        return cur - 16;
    if ((cur >> 4) < (final >> 4))
        return cur + 16;
    return cur;
}

/* The registers of an InterWave voice that move by themselves, by one a
   frame, whenever the chip works on the voice: the left offset and the
   effects volume in either mode, the right offset where it is one (15h
   bit 5) and not the pan position. On a real UltraSound PnP a left offset
   100h above its final value is 89 lower after 2 ms in the GF1 mode too,
   and a pan position stays what it is. Returns whether one is on its way. */
static int
gus_iw_slew_voice(gus_t *gus, const int d)
{
    const int offsets = !!(gus->synth_mode[d] & 0x20);

    gus->l_offset[d]    = gus_iw_slew(gus->l_offset[d], gus->l_offset_final[d]);
    gus->effects_vol[d] = gus_iw_slew(gus->effects_vol[d], gus->effects_vol_final[d]);
    if (offsets)
        gus->r_offset[d] = gus_iw_slew(gus->r_offset[d], gus->r_offset_final[d]);

    return ((gus->l_offset[d] ^ gus->l_offset_final[d]) & 0xfff0) || ((gus->effects_vol[d] ^ gus->effects_vol_final[d]) & 0xfff0)
        || (offsets && ((gus->r_offset[d] ^ gus->r_offset_final[d]) & 0xfff0));
}

/* Whether an InterWave voice's loop is a ring: in the enhanced mode a forward
   loop with the PCM operation bit (0Dh bit 2) has END - START + 1 samples.
   The address runs on past END, the sample after the one at END is the one
   at START, and at END + 1 the address is taken back to START. On a real
   UltraSound PnP a voice from 10 to 30 visits 29, 30, 10, 11 at a rate of
   1.0 (30, 11, 12 without the bit) and 27, 29, 10, 12 at 2.0; at 0.25 it
   plays three steps from the sample at 30 to the one at 10 after 30.
   Backwards and bidirectional loops do not change with the bit, and the GF1
   mode does not have this. */
static int
gus_iw_ring(const gus_t *gus, const int d)
{
    return gus->iw_enhanced && ((gus->ctrl[d] & 0x58) == 0x08) && (gus->rctrl[d] & 4);
}

/* One voice of the InterWave for one frame. A real UltraSound PnP does what
   the GF1 does, in both of its modes: the same volume curve (within 0.04 dB
   from EFFh down to 5FFh), interpolation at every rate, 16-bit samples as
   256 times the 8-bit ones. It differs in four things: all 9 bits of the
   address fraction count, the pan positions have their own table, which the
   enhanced mode can replace by two offsets (15h bit 5), and the value of
   the volume LFO register is added to the volume, four steps to the count. */
static void
gus_iw_mix_voice(gus_t *gus, const int d)
{
    const uint32_t addr = (uint32_t) (gus->cur[d] >> 9);
    const int      frac = gus->cur[d] & 0x1ff;
    const int      seam = gus_iw_ring(gus, d) && (addr == (uint32_t) (gus->end[d] >> 9));
    const int32_t  s0   = gus_iw_sample(gus, d, addr);
    const int32_t  s1   = gus_iw_sample(gus, d, seam ? (uint32_t) (gus->start[d] >> 9) : (addr + 1));
    const int32_t  s    = (int16_t) (((s0 * (512 - frac)) >> 9) + ((s1 * frac) >> 9));
    int            vol  = (gus->rcur[d] >> 10) + (4 * (int8_t) gus->lfo_vol[d]);

    if (vol > 4095)
        vol = 4095;
    else if (vol < 0)
        vol = 0;

    if (gus->synth_mode[d] & 0x20) {
        gus->out_l += gus_vol_scale(s, vol - (gus->l_offset[d] >> 4));
        gus->out_r += gus_vol_scale(s, vol - (gus->r_offset[d] >> 4));
    } else {
        const int pan = (gus->r_offset[d] >> 8) & 0xf;

        gus->out_l += gus_vol_scale(s, vol - gus_iw_pan_att[pan]);
        gus->out_r += gus_vol_scale(s, vol - gus_iw_pan_att[15 - pan]);
    }

    /* What the voice sends to the effects accumulators chosen in 14h, in the
       enhanced mode: its sample at the volume less the effects volume, or
       (15h bit 4) at the effects volume alone. Each accumulator is kept in
       16 bits after every addition. */
    if (gus->iw_enhanced && gus->effects_accum[d]) {
        const int     evol = gus->effects_vol[d] >> 4;
        const int32_t send = gus_vol_scale(s, (gus->synth_mode[d] & 0x10) ? evol : (vol - evol));

        for (int a = 0; a < 8; a++) {
            if (gus->effects_accum[d] & (1 << a)) {
                const int32_t sum = gus->effects_sum[a] + send;

                gus->effects_sum[a] = (sum > 32767) ? 32767 : ((sum < -32768) ? -32768 : sum);
            }
        }
    }
}

/* Whether the effects path needs the InterWave to work on voice d in every
   frame: it sends to an accumulator, or it takes one. */
static int
gus_iw_effects_voice(const gus_t *gus, const int d)
{
    return (gus->synth_mode[d] & 0x01) || (gus->iw_enhanced && gus->effects_accum[d]);
}

/* An effects processor of the InterWave (15h bit 0): voice d takes the
   effects accumulator d mod 8 when the chip works on it, after it has read
   its own samples and sent them. It writes the accumulator to the card's
   memory as a 16-bit sample at its effects address (11h, 12h: 22 bits of
   words, under the two bits of 10h) and clears it; reading the memory back
   some frames later as an ordinary voice, it is a delay. The write address
   goes up by one a frame, whatever the voice's rate is. From END it goes
   to START if the voice is a forward loop with the PCM operation bit (the
   ring of gus_iw_ring(), of the same length), and to 0 in every other
   case. A stopped voice does not write and its address stands, but it
   clears its accumulator all the same. In the GF1 mode nothing is sent, and
   an effects processor left running writes zeros.

   All of this is what a real UltraSound PnP does, where the memory port
   reads every word of it back: what is sent (for 11 samples, 31 pairs of
   volume and effects volume and 8 values of the volume LFO register), the
   limit after each addition (+max, +max, -max gives 003Fh), who takes the
   accumulator (two processors on one get what was sent since the other
   took it), the write address at END, and the delays (with the write
   address n above the read address the output is n frames late; with both
   equal it is a whole line late, since the voice reads before it writes). */
static void
gus_iw_effects_take(gus_t *gus, const int d)
{
    int32_t *sum = &gus->effects_sum[d & 7];

    if (!(gus->ctrl[d] & 3)) {
        uint32_t       cell  = (uint32_t) (gus->effects_addr[d] >> 9) & 0x3fffff;
        const uint32_t upper = gus->iw_enhanced ? ((uint32_t) gus->synth_upper[d] << 22) : 0;
        const uint32_t at    = ((upper | cell) << 1) & 0xffffff;
        const uint32_t low   = gus_ram_at(gus, at);
        const uint32_t high  = gus_ram_at(gus, at + 1);

        if (low < gus->gus_end_ram)
            gus->ram[low] = *sum & 0xff;
        if (high < gus->gus_end_ram)
            gus->ram[high] = (*sum >> 8) & 0xff;

        if (cell < ((uint32_t) (gus->end[d] >> 9) & 0x3fffff))
            cell++;
        else if (((gus->ctrl[d] & 0x58) == 0x08) && (gus->rctrl[d] & 4))
            cell = (uint32_t) (gus->start[d] >> 9) & 0x3fffff;
        else
            cell = 0;
        gus->effects_addr[d] = (uint64_t) cell << 9;
    }
    *sum = 0;
}

/* One voice of the GF1 for one frame, in the chip's arithmetic (gf1.v, as
   above): the sample is interpolated with the upper 8 bits of the address
   fraction, scaled by the volume less the pan position's attenuation, and
   the results are added up. */
static void
gus_gf1_mix_voice(gus_t *gus, const int d)
{
    const int      wide = !!(gus->ctrl[d] & 4);
    const uint32_t addr = (uint32_t) (gus->cur[d] >> 9);
    const int      frac = (gus->cur[d] >> 1) & 0xff;
    const int32_t  s0   = gus_gf1_sample(gus, addr, wide);
    const int32_t  s1   = gus_gf1_sample(gus, addr + 1, wide);
    const int32_t  s    = (int16_t) (((s0 * (256 - frac)) >> 8) + ((s1 * frac) >> 8));
    const int      pan  = gus->pan_r[d] & 0xf;
    int            vol  = gus->rcur[d] >> 10;

    if (vol > 4095)
        vol = 4095;
    else if (vol < 0)
        vol = 0;

    gus->out_l += gus_gf1_scale(s, vol, pan);
    gus->out_r += gus_gf1_scale(s, vol, 15 - pan);
}

/* One voice for one frame: its address and its volume ramp, stepped the way
   the chips do it (gf1.v, a real UltraSound and a real UltraSound PnP). Both
   return whether the step would pass the end, also for a stopped voice,
   which does not move.

   The address: a step is taken unless it would pass the end (the start when
   the voice runs backwards), so a step that lands exactly on it is taken. A
   voice that would pass it wraps by what the step was too long when it loops,
   and otherwise stops where it stands. The GF1's sum is as wide as mask (29
   bits), so a step past the top or the bottom of the address range wraps
   around without ending the voice. The InterWave's sum does not wrap: on a
   real UltraSound PnP a voice two samples under the top of the range stops
   there, and one that runs backwards from address 1 stops on it. The
   frequency is 15 bits of increment.

   The ramp: its end is handled as for the address. The GF1 adds the whole
   increment on one frame in 1, 8, 64 or 512 of its frame counter, and which
   one depends on the voice number. The InterWave adds that fraction of it
   on every frame, in bits below the 12 of the volume. */
static inline __attribute__((always_inline)) int
gus_step_wave(gus_t *gus, const int d, const uint64_t inc, const uint64_t mask)
{
    /* without a mask the sum does not wrap (the InterWave: 24 bits of
       address and 9 of fraction) */
    const uint64_t keep = mask ? mask : 0x1ffffffffULL;
    const int      ring = !mask && gus_iw_ring(gus, d);
    const int64_t  lo   = (int64_t) (gus->start[d] & keep);
    const int64_t  hi   = (int64_t) (gus->end[d] & keep);
    /* a ring's address runs up to the sample after END (gus_iw_ring()) */
    const int64_t  top  = hi + (ring ? 511 : 0);
    const int      down = !!(gus->ctrl[d] & 0x40);
    const int64_t  sum  = down ? ((int64_t) gus->cur[d] - (int64_t) inc) : ((int64_t) gus->cur[d] + (int64_t) inc);
    const int64_t  next = mask ? (int64_t) ((uint64_t) sum & mask) : sum;
    const int      past = down ? (next < lo) : (next > top);

    if (gus->ctrl[d] & 3)
        return past;

    if (!past)
        gus->cur[d] = (uint64_t) next;
    else {
        const int64_t over = down ? (lo - next) : (next - top);

        if (gus->ctrl[d] & 8) {
            if (gus->ctrl[d] & 0x10)
                gus->ctrl[d] ^= 0x40;
            gus->cur[d] = (uint64_t) ((gus->ctrl[d] & 0x40) ? (hi - over) : (lo + over - ring)) & keep;
        } else if (gus->rctrl[d] & 4)
            gus->cur[d] = (uint64_t) next & keep; /* rollover: the IRQ, and on it goes */
        else
            gus->ctrl[d] |= 1;

        if (gus->ctrl[d] & 0x20)
            gus->waveirqs[d] = 1;
    }

    return past;
}

/* Whether this is one of the frames on which voice d's ramp steps. */
static int
gus_gf1_ramp_frame(const gus_t *gus, const int d)
{
    return !((gus->frame ^ ~(uint32_t) d) & ((1u << (3 * (gus->rrate[d] >> 6))) - 1));
}

/* The volume is 12 bits with 10 bits below them (rcur); keep says which of
   those the chip has. The GF1 keeps the new volume in its 12 bits before it
   compares it with the ramp's end (gf1.v): a step past the end of the range
   comes back in at the other end, and the ramp runs on (wraps): on a real
   UltraSound (board 3.7) a ramp down from FC0h to a start of 00h in steps
   of 63 reads 03Fh, 000h, FC1h, F82h and never stops. The InterWave takes
   such a step as the end of the ramp: on a real UltraSound PnP, in both
   modes, the same ramp stops on 000h, one from 050h at rate 7Fh on 001h,
   and one up from FE0h to an end of FFh on FEFh. AMD's PLAY.EXE and the
   module player of Gravis' Windows drivers fade a voice out like that and
   wait for the ramp to stop. */
static inline __attribute__((always_inline)) int
gus_step_ramp(gus_t *gus, const int d, const int inc, const int keep, const int wraps)
{
    const int vol  = gus->rcur[d] & keep;
    const int lo   = gus->rstart[d] & keep;
    const int hi   = gus->rend[d] & keep;
    const int down = !!(gus->rctrl[d] & 0x40);
    const int sum  = down ? (vol - inc) : (vol + inc);
    const int next = wraps ? (sum & keep) : sum;
    const int past = down ? (next < lo) : (next > hi);

    if (gus->rctrl[d] & 3)
        return past;

    if (!past)
        gus->rcur[d] = next;
    else {
        const int over = down ? (lo - next) : (next - hi);

        if (gus->rctrl[d] & 8) {
            if (gus->rctrl[d] & 0x10)
                gus->rctrl[d] ^= 0x40;
            gus->rcur[d] = ((gus->rctrl[d] & 0x40) ? (hi - over) : (lo + over)) & keep;
        } else
            gus->rctrl[d] |= 1;

        if (gus->rctrl[d] & 0x20)
            gus->rampirqs[d] = 1;
    }

    return past;
}

static int
gus_gf1_step_wave(gus_t *gus, const int d)
{
    return gus_step_wave(gus, d, gus->freq[d] >> 1, 0x1fffffff);
}

static int
gus_gf1_step_ramp(gus_t *gus, const int d)
{
    return gus_step_ramp(gus, d, (gus->rrate[d] & 63) << 10, 0x3ffc00, 1);
}

/* The voice IRQ, at the time the chip works on voice d. The chip holds
   one voice's IRQ at a time: its number, and whether its address, its ramp or
   both ask. A voice asks while its IRQ is enabled and it has passed its end
   since the last acknowledge, or would pass it with this frame's step. That
   includes a voice or ramp that stands stopped at its end, so such a voice's
   IRQ comes back after every acknowledge.

   A read of 8Fh acknowledges. The IRQ is gone from 2x6 at once, but the
   chip carries the acknowledge out when it next works on the voice it was
   for, and takes no IRQ of that kind before. So the next voice in order that
   asks is taken next, and the same voice again only a frame later.

   gf1.v, a real UltraSound (board 3.7) and a real UltraSound PnP: a stopped
   voice at its end is back in 2x6 1.1 to 1.9 frames after the read of 8Fh,
   and three of them are named by 8Fh in turn, in the order of their numbers.
   On the InterWave the voice's own pending bits are up while its IRQ is
   held and until the acknowledge is carried out (a real UltraSound PnP
   mostly still reads A1h right after the read of 8Fh); on the GF1 they are
   only up from passing the end to the read of 8Fh (the UltraSound reads 21h).

   Returns 1 when an IRQ was taken. */
static int
gus_voice_irq(gus_t *gus, const int d, const int wave_end, const int ramp_end)
{
    const int wave  = (gus->ctrl[d] & 0x20) && (gus->waveirqs[d] || wave_end) && !gus->irq_wave_ack;
    const int ramp  = (gus->rctrl[d] & 0x20) && (gus->rampirqs[d] || ramp_end) && !gus->irq_ramp_ack;
    int       taken = 0;

    if (!gus->irq_wave && !gus->irq_ramp && (wave || ramp)) {
        gus->irq_wave  = wave;
        gus->irq_ramp  = ramp;
        gus->irq_voice = d;
        taken          = 1;
        if (gus->type == GUS_INTERWAVE) {
            gus->waveirqs[d] |= wave;
            gus->rampirqs[d] |= ramp;
        }
    }
    /* the acknowledge is for the voice that was read from 8Fh, which another
       voice's IRQ of the other kind may have followed by now */
    if ((gus->irq_wave_ack || gus->irq_ramp_ack) && (d == gus->irq_ack_voice))
        gus_voice_irq_acked(gus);

    return taken;
}

/* What the voices at rest add to a frame together: summed once, for as long
   as the same voices rest. */
static void
gus_rest_add(gus_t *gus)
{
    if (gus->rest_of != gus->still) {
        gus->rest_of = gus->still;
        gus->rest_l  = 0;
        gus->rest_r  = 0;
        for (int d = 0; d < 32; d++) {
            if (gus->still & (1u << d)) {
                gus->rest_l += gus->still_l[d];
                gus->rest_r += gus->still_r[d];
            }
        }
    }
    gus->out_l += gus->rest_l;
    gus->out_r += gus->rest_r;
}

/* Every voice at rest and none that asks for an IRQ: the frame is the one
   before it. */
static int
gus_frame_stands(gus_t *gus)
{
    if (!gus->still_all || (gus->still != gus->still_all) || gus->irq_wave_ack || gus->irq_ramp_ack)
        return 0;

    gus->out_l = gus->still_all_l;
    gus->out_r = gus->still_all_r;
    return 1;
}

/* A frame is done: it can stand for the next ones while every one of the
   voices in all is at rest and none of them asks for an IRQ or will. */
static void
gus_frame_keep(gus_t *gus, const uint32_t all, const int voices)
{
    gus->still_all = 0;
    if (gus->still == all) {
        int asks = 0;

        for (int d = 0; d < voices; d++) {
            const uint32_t bit = 1u << d;

            asks |= (gus->ctrl[d] & 0x20) && (gus->waveirqs[d] || (gus->still_wave_end & bit));
            asks |= (gus->rctrl[d] & 0x20) && (gus->rampirqs[d] || (gus->still_ramp_end & bit));
        }
        if (!asks)
            gus->still_all = all;
    }
    gus->still_all_l = gus->out_l;
    gus->still_all_r = gus->out_r;
}

/* One frame of the GF1: the active voices are mixed and stepped, the others
   are left alone, and the sum is kept in 16 bits. A stopped voice is mixed
   like a running one: it plays the sample it stands on, at its volume. */
static void
gus_gf1_frame(gus_t *gus)
{
    /* of the voices at rest, only one with an IRQ enabled can ask, and only
       the voice whose IRQ is held carries out an acknowledge */
    const uint32_t care = gus->still_irq | (1u << gus->irq_voice) | (1u << gus->irq_ack_voice);
    const uint32_t all  = (gus->voices >= 32) ? UINT32_MAX : ((1u << gus->voices) - 1);
    const uint32_t todo = ~gus->still | care;
    int            irqs = 0;

    if (gus_frame_stands(gus))
        return;

    /* a voice at rest adds the same until the guest writes to the card, and
       stands as near its ends as it did */
    gus_rest_add(gus);
    for (int d = 0; d < gus->voices; d++) {
        const uint32_t bit = 1u << d;
        const int32_t  l   = gus->out_l;
        const int32_t  r   = gus->out_r;
        int            wave_end;
        int            ramp_end;

        if (!(todo & bit))
            continue;
        if (gus->still & bit) {
            wave_end = !!(gus->still_wave_end & bit);
            ramp_end = (gus->still_ramp_end & bit) && gus_gf1_ramp_frame(gus, d);
        } else {
            /* where a stopped address or ramp stands only counts when it
               can ask for an IRQ */
            const int wave_idle = (gus->ctrl[d] & 3) && !(gus->ctrl[d] & 0x20);
            const int ramp_idle = (gus->rctrl[d] & 3) && !(gus->rctrl[d] & 0x20);

            gus_gf1_mix_voice(gus, d);
            wave_end = wave_idle ? 0 : gus_gf1_step_wave(gus, d);
            if ((gus->ctrl[d] & 3) && (gus->rctrl[d] & 3)) {
                const int past = ramp_idle ? 0 : gus_gf1_step_ramp(gus, d);

                gus->still_l[d] = gus->out_l - l;
                gus->still_r[d] = gus->out_r - r;
                gus->still |= bit;
                gus->still_wave_end = (gus->still_wave_end & ~bit) | (wave_end ? bit : 0);
                gus->still_ramp_end = (gus->still_ramp_end & ~bit) | (past ? bit : 0);
                gus->still_irq      = (gus->still_irq & ~bit) | (((gus->ctrl[d] | gus->rctrl[d]) & 0x20) ? bit : 0);
                ramp_end            = past && gus_gf1_ramp_frame(gus, d);
            } else
                ramp_end = !ramp_idle && gus_gf1_ramp_frame(gus, d) && gus_gf1_step_ramp(gus, d);
        }

        /* only a voice with an IRQ enabled can ask, and only the voice whose
           IRQ is held carries out an acknowledge */
        if (((gus->ctrl[d] | gus->rctrl[d]) & 0x20) || (d == gus->irq_voice))
            irqs |= gus_voice_irq(gus, d, wave_end, ramp_end);
    }

    if (gus->out_l > 32767)
        gus->out_l = 32767;
    else if (gus->out_l < -32768)
        gus->out_l = -32768;
    if (gus->out_r > 32767)
        gus->out_r = 32767;
    else if (gus->out_r < -32768)
        gus->out_r = -32768;

    gus_frame_keep(gus, all, gus->voices);

    if (irqs)
        gus_update_int_status(gus);
}

/* The InterWave's LFOs, one of the 64 a frame (InterWave programmer's guide,
   "LFO Processing"): two for each voice, one for its volume and one for its
   frequency, with 16 bytes of parameters each in the card's memory at the
   LFO base address:

     +0  CONTROL: bit 15 enable, 14 the second set of values, 13 shift,
         12 invert, bits 10-0 the waveform's increment
     +2  DEPTHFINAL, +3 DEPTHINC
     +8  TWAVE and +10 DEPTH, +12 and +14 the second set

   An enabled LFO takes the triangle's magnitude from TWAVE (14 bits and a
   sign, or with shift 15 bits and no sign), multiplies it by the 13 bits of
   DEPTH and puts the upper 7 bits of the product with the sign into the
   voice's LFO register, as an 8-bit two's complement; TWAVE goes back with
   the increment added. Every eighth frame one LFO's depth moves by DEPTHINC
   towards 32 times DEPTHFINAL.

   A real UltraSound PnP: with an increment of 400h and a depth of 1FFFh the
   volume LFO's register reads 00h, 07h, 0Fh ... 7Fh, 77h ... 00h, F9h ...
   81h, a step every 64 frames; with shift 00h, 03h, 07h ... 7Fh; from
   3F00h in steps of 1 it reads 7Dh twice and then 7Eh (3F02h is the first
   position that gives 7Eh); a depth on its way moves 86 times a second.
   The frequency LFO's register only moves while the voice runs. */
static void
gus_iw_lfo_frame(gus_t *gus)
{
    const int      v    = gus->lfo_cur_voice;
    const int      freq = gus->lfo_cur_mode;
    const uint32_t at   = gus_ram_at(gus, ((uint32_t) (gus->lfo_base & 0x3fff) << 10) | (v << 5) | (freq << 4));

    if (!(v & 3) && !freq) {
        /* the depth of one LFO: all 64 in turn, one every 8 frames */
        const uint32_t ramp = gus_ram_at(gus, ((uint32_t) (gus->lfo_base & 0x3fff) << 10) | (gus->lfo_cur_ramp_voice << 5) | (gus->lfo_cur_ramp_mode << 4));

        if ((ramp + 15) < gus->gus_end_ram) {
            const int which = (gus->ram[ramp + 1] & 0x40) ? 14 : 10;
            const int final = gus->ram[ramp + 2] * 32;
            const int inc   = gus->ram[ramp + 3];
            int       depth = (gus->ram[ramp + which] | (gus->ram[ramp + which + 1] << 8)) & 0x1fff;

            if ((gus->ram[ramp + 1] & 0x80) && (depth != final)) {
                if (depth < final)
                    depth = ((depth + inc) < final) ? (depth + inc) : final;
                else
                    depth = ((depth - inc) > final) ? (depth - inc) : final;
                gus->ram[ramp + which]     = depth & 0xff;
                gus->ram[ramp + which + 1] = depth >> 8;
            }
        }
        gus->lfo_cur_ramp_mode++;
        if (gus->lfo_cur_ramp_mode == 0)
            gus->lfo_cur_ramp_voice++;
    }

    if (((at + 15) < gus->gus_end_ram) && (gus->ram[at + 1] & 0x80)) {
        const uint16_t control = gus->ram[at] | (gus->ram[at + 1] << 8);
        const int      which   = (control & 0x4000) ? 12 : 8;
        const int      depth   = (gus->ram[at + which + 2] | (gus->ram[at + which + 3] << 8)) & 0x1fff;
        const uint16_t twave   = gus->ram[at + which] | (gus->ram[at + which + 1] << 8);
        const uint16_t next    = twave + (control & 0x07ff);
        int            value;

        /* the value comes from the position as it was read */
        gus->ram[at + which]     = next & 0xff;
        gus->ram[at + which + 1] = next >> 8;

        if (control & 0x2000) {
            value = (((twave & 0x8000) ? (~twave & 0x7fff) : (twave & 0x7fff)) * depth) >> 21;
            if (control & 0x1000)
                value = -value;
        } else {
            value = (((twave & 0x4000) ? (~twave & 0x3fff) : (twave & 0x3fff)) * depth) >> 20;
            if (!(twave & 0x8000) != !(control & 0x1000))
                value = -value;
        }

        if (!freq || !(gus->ctrl[v] & 3)) {
            uint8_t *reg = freq ? &gus->lfo_freq[v] : &gus->lfo_vol[v];

            /* a new value changes what the voice plays, also at rest */
            if (*reg != (uint8_t) value)
                gus->still &= ~(1u << v);
            *reg = (uint8_t) value;
        }
    }

    gus->lfo_cur_mode++;
    if (gus->lfo_cur_mode == 0)
        gus->lfo_cur_voice++;
}

static void gus_iw_frame(gus_t *gus);

static void gus_iw_aux1_frame(gus_t *gus);

void
gus_poll_wave(void *priv)
{
    gus_t *gus = (gus_t *) priv;

    /* The frame that ends here goes to the source. */
    if (gus->frame_latch != 0)
        gus_frame_put(gus, gus->out_l, gus->out_r, gus->frame_latch);
    gus_update(gus);

    gus->frame_latch = gus->samp_latch;
    timer_advance_u64(&gus->samp_timer, gus->samp_latch);

    /* A GF1 that is reset or has its DAC enable off (4Ch bits 0 and 1) leaves
       the word its DAC got last standing: the output keeps that level, and
       the card's output coupling lets it go (gus_lowcut()). A real UltraSound
       (board 3.7) stopped in the middle of a 200 Hz square wave by 4Ch = 05h,
       00h, or 00h and 01h goes on from the level it was at, without a step.
       So a program that resets the GF1 on its way out does not click. */
    if ((gus->type == GUS_INTERWAVE) || ((gus->reset & 3) == 3))
        gus->out_l = gus->out_r = 0;

    if ((gus->type == GUS_INTERWAVE) && gus->iw_enhanced && (gus->synth_global & 0x02))
        gus_iw_lfo_frame(gus);

    /* the frame counter stands while the reset bit holds the GF1, and the
       first frame after that is frame 0 */
    gus->frame = (gus->reset & 1) ? (gus->frame + 1) : UINT32_MAX;

    if ((gus->reset & 3) == 3) {
        if (gus->type != GUS_INTERWAVE)
            gus_gf1_frame(gus);
        else
            gus_iw_frame(gus);
    }
    if (gus->type == GUS_INTERWAVE) {
        if (gus->ad1848.rec_enable)
            gus_iw_aux1_frame(gus);
        else
            gus->aux1_kept = 0;
    }
}

/* The InterWave's frame. Voices at rest are kept as on the GF1
   (gus_gf1_frame()). */
static void
gus_iw_frame(gus_t *gus)
{
    int      update_irqs = 0;
    int      count;
    uint32_t todo;

    if (gus_frame_stands(gus))
        return;
    /* of the voices at rest, only one with an IRQ enabled can ask, and only
       the voice whose IRQ is held carries out an acknowledge */
    todo = ~gus->still | gus->still_irq | (1u << gus->irq_voice) | (1u << gus->irq_ack_voice);
    gus_rest_add(gus);
    /* In its GF1 mode the InterWave works on the active voices only, like
       the GF1: on a real UltraSound PnP with 14 active voices, voice 20
       does not move. With fewer than 14 written (0Eh = C5h: six) it
       works on those only, voice 5 and not voice 6, in frames as long as
       with 14. The enhanced mode has all 32. */
    count = gus_voices_worked(gus);
    for (int d = 0; d < count; d++) {
        const uint32_t bit      = 1u << d;
        const int32_t  l        = gus->out_l;
        const int32_t  r        = gus->out_r;
        int            wave_end = 0;
        int            ramp_end = 0;
        int            rest     = 0;

        if (!(todo & bit))
            continue;
        if (gus->still & bit) {
            wave_end = !!(gus->still_wave_end & bit);
            ramp_end = !!(gus->still_ramp_end & bit);
        } else if (gus->iw_enhanced && (gus->synth_mode[d] & 0x02))
            rest = 1; /* the enhanced mode has switched this voice off */
        else {
            /* what changes a voice from frame to frame without a write to
               the card: its offsets and its effects volume on their way
               (and the enhanced mode's LFOs, which end a voice's rest
               themselves) */
            int moving;
            /* A stopped voice is heard like a running one: it plays the
               sample it stands on, at its volume (a real UltraSound PnP
               keeps its output level when a voice is stopped). */
            /* The frequency with the voice's frequency LFO value added, in
               the 10 bits of its fraction: the lowest one is the enhanced
               mode's (on a real UltraSound PnP 401h is 975 ppm above 400h
               there and the same as 400h in the GF1 mode, and an LFO value
               of 31 raises the pitch by 31/1024). The address has 9 bits
               of fraction: the tenth is kept beside it. */
            const int inc = gus_iw_inc(gus, d);

            gus_iw_mix_voice(gus, d);
            if (gus->synth_mode[d] & 0x01)
                gus_iw_effects_take(gus, d);
            moving = gus_iw_slew_voice(gus, d);

            /* The address and the ramp step as on the GF1 (gus_step_wave()),
               the ramp by its increment's share on every frame. A real
               UltraSound PnP: a voice from 10h to 14h at a rate of 1.5
               stops on 13h, a loop is seen on its end and not on its start,
               a ramp from 100h to 150h in steps of 3 stops on 14Eh, and
               one that loops in steps of 5 visits 105h to 150h. Where a
               stopped address or ramp stands only counts when it can ask
               for an IRQ. */
            if (!(gus->ctrl[d] & 3) || (gus->ctrl[d] & 0x20))
                wave_end = gus_step_wave(gus, d, (uint64_t) ((inc + gus->cur_half[d]) >> 1), 0);
            if (!(gus->ctrl[d] & 3))
                gus->cur_half[d] = (inc + gus->cur_half[d]) & 1;
            if (!(gus->rctrl[d] & 3) || (gus->rctrl[d] & 0x20))
                ramp_end = gus_step_ramp(gus, d, gus->rfreq[d], 0x3fffff, 0);

            /* a voice on the effects path adds to an accumulator or takes
               one in every frame */
            rest = (gus->ctrl[d] & 3) && (gus->rctrl[d] & 3) && !moving && !gus_iw_effects_voice(gus, d);
        }

        /* at rest: it adds the same until the guest writes to the card, and
           stands as near its ends as it did */
        if (rest) {
            gus->still_l[d] = gus->out_l - l;
            gus->still_r[d] = gus->out_r - r;
            gus->still |= bit;
            gus->still_wave_end = (gus->still_wave_end & ~bit) | (wave_end ? bit : 0);
            gus->still_ramp_end = (gus->still_ramp_end & ~bit) | (ramp_end ? bit : 0);
            gus->still_irq      = (gus->still_irq & ~bit) | (((gus->ctrl[d] | gus->rctrl[d]) & 0x20) ? bit : 0);
        }

        /* only a voice with an IRQ enabled can ask, and only the voice whose
           IRQ is held carries out an acknowledge */
        if (((gus->ctrl[d] | gus->rctrl[d]) & 0x20) || (d == gus->irq_voice))
            update_irqs |= gus_voice_irq(gus, d, wave_end, ramp_end);
    }
    /* the sum is kept in 16 bits, as on the GF1: on a real UltraSound PnP
       five voices at a quarter of the range are no louder than four */
    if (gus->out_l > 32767)
        gus->out_l = 32767;
    else if (gus->out_l < -32768)
        gus->out_l = -32768;
    if (gus->out_r > 32767)
        gus->out_r = 32767;
    else if (gus->out_r < -32768)
        gus->out_r = -32768;
    gus_frame_keep(gus, (count >= 32) ? UINT32_MAX : ((1u << count) - 1), count);

    if (update_irqs)
        gus_update_int_status(gus);
}

void
gus_ics2101_filter(void *priv, int channel, double *out_l, double *out_r)
{
    ics2101_t *ics2101 = (ics2101_t *) priv;

    double temp_l = 0.0;
    double temp_r = 0.0;
    double master_l = 0.0;
    double master_r = 0.0;

    uint8_t ctrl_l = ics2101->channels[channel].ctrl[0];
    uint8_t ctrl_r = ics2101->channels[channel].ctrl[1];
    if (!(ctrl_l & 0xC)) { /* Normal mode */
        if (ctrl_l & 1)
            temp_l += *out_l * ics2101->channels[channel].level[0];
        if (ctrl_l & 2)
            temp_r += *out_l * ics2101->channels[channel].level[0];
        if (ctrl_r & 1)
            temp_l += *out_r * ics2101->channels[channel].level[1];
        if (ctrl_r & 2)
            temp_r += *out_r * ics2101->channels[channel].level[1];
    } else { /* Stereo or Balance/Pan mode */
        if (ctrl_l & 2) { /* Mono/Pan */
            temp_l = (*out_l + *out_r) * 0.5 * ics2101->channels[channel].level[(ctrl_l & 1)];
            temp_r = (*out_r + *out_l) * 0.5 * ics2101->channels[channel].level[!(ctrl_l & 1)];
        } else { /* Stereo/Balance */
            temp_l = ((ctrl_l & 1) ? *out_l : *out_r) * ics2101->channels[channel].level[(ctrl_l & 1)];
            temp_r = ((ctrl_l & 1) ? *out_r : *out_l) * ics2101->channels[channel].level[!(ctrl_l & 1)];
        }
    }

    /* Master */
    ctrl_l = ics2101->channels[GUS_ICS2101_MASTER].ctrl[0];
    ctrl_r = ics2101->channels[GUS_ICS2101_MASTER].ctrl[1];
    if (!(ctrl_l & 0xC)) { /* Normal mode */
        if (ctrl_l & 1)
            master_l += temp_l * ics2101->channels[GUS_ICS2101_MASTER].level[0];
        if (ctrl_l & 2)
            master_r += temp_l * ics2101->channels[GUS_ICS2101_MASTER].level[0];
        if (ctrl_r & 1)
            master_l += temp_r * ics2101->channels[GUS_ICS2101_MASTER].level[1];
        if (ctrl_r & 2)
            master_r += temp_r * ics2101->channels[GUS_ICS2101_MASTER].level[1];
    } else { /* Stereo or Balance mode - no mono/pan for master */
        master_l = ((ctrl_l & 1) ? temp_l : temp_r) * ics2101->channels[GUS_ICS2101_MASTER].level[(ctrl_l & 1)];
        master_r = ((ctrl_l & 1) ? temp_r : temp_l) * ics2101->channels[GUS_ICS2101_MASTER].level[!(ctrl_l & 1)];
    }

    *out_l = master_l;
    *out_r = master_r;
}

#define GUS_RECORD_CLAMP(x) (((x) < -32768) ? -32768 : (((x) > 32767) ? 32767 : (x)))

/* filter when freq < capture rate */
#define GUS_RECORD_ANTIALIAS 1

/* nyquist anti alias */
#define GUS_RECORD_AA_NYQ 0.9

/* audio filter called on filter rate change */
static void
gus_record_aa_design(gus_t *gus, int out_rate, int in_rate)
{
    const double fc    = (GUS_RECORD_AA_NYQ * 0.5) * ((double) out_rate);
    const double w0    = (2.0 * M_PI * fc) / ((double) in_rate);
    const double cw    = cos(w0);
    const double sw    = sin(w0);
    const double alpha = sw / (2.0 * 0.70710678118654752);
    const double a0    = 1.0 + alpha;

    gus->record_aa_b0_mic = ((1.0 - cw) / 2.0) / a0;
    gus->record_aa_b1_mic = (1.0 - cw) / a0;
    gus->record_aa_b2_mic = gus->record_aa_b0_mic;
    gus->record_aa_a1_mic = (-2.0 * cw) / a0;
    gus->record_aa_a2_mic = (1.0 - alpha) / a0;
}

static double
gus_record_aa_step(gus_t *gus, int ch, double x)
{
    const double y = (gus->record_aa_b0_mic * x) + gus->record_aa_z1_mic[ch];

    gus->record_aa_z1_mic[ch] = (gus->record_aa_b1_mic * x) - (gus->record_aa_a1_mic * y)
                                + gus->record_aa_z2_mic[ch];
    gus->record_aa_z2_mic[ch] = (gus->record_aa_b2_mic * x) - (gus->record_aa_a2_mic * y);

    return y;
}

static void
gus_put_buffer(int16_t *host, int16_t *line, int len, void *priv)
{
    gus_t                *gus = (gus_t *) priv;

    /* divisor is rate capture device opened at*/
    const int cap_rate = sound_backend_input_get_rate();
    const int denom    = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    const int rate = gus->adc_freq;

    int c;
    int gain_l;
    int gain_r;
    int sel_l_mic, sel_l_linel;
    int sel_r_mic, sel_r_liner;
    int interp;
    int filt;

    /* freq is 0 until the guest programs a rate  */
    if (rate <= 0)
        return;

    if ((denom != gus->record_denom_mic) || (rate != gus->record_rate_mic)) {
        gus->record_denom_mic      = denom;
        gus->record_rate_mic       = rate;
        gus->record_phase_mic      = 0;
        gus->record_prev_l_mic     = 0;
        gus->record_prev_r_mic     = 0;
        gus->record_prev_valid_mic = 0;

        gus->record_aa_z1_mic[0] = 0.0;
        gus->record_aa_z1_mic[1] = 0.0;
        gus->record_aa_z2_mic[0] = 0.0;
        gus->record_aa_z2_mic[1] = 0.0;
        gus->record_aa_active_mic = 0;

#if GUS_RECORD_ANTIALIAS
        /* only when decimating */
        if (rate < denom) {
            gus_record_aa_design(gus, rate, denom);
            gus->record_aa_active_mic = 1;
        }
#endif
    }

    interp = (rate != denom);
    filt   = gus->record_aa_active_mic;

    gain_l = 8;
    gain_r = 8;

    sel_l_mic = sel_r_mic = 0;
    sel_l_linel = sel_r_liner = 0;

    sel_l_mic = sel_r_mic = (gus->latch_enable & 0x04) ? 1 : 0;
    sel_l_linel = sel_r_liner = !(gus->latch_enable & 0x01) ? 1 : 0;

    for (c = 0; c < len * 2; c += 2) {
        const int32_t cap_l = (int32_t) line[c];
        const int32_t cap_r = (int32_t) line[c + 1];

        /* mic is the host's input, mixed to mono. truncating division for dc symmetry */
        const int32_t mic = ((int32_t) host[c] + (int32_t) host[c + 1]) / 2;

        int32_t mix_l = (mic * sel_l_mic) + (cap_l * sel_l_linel);
        int32_t mix_r = (mic * sel_r_mic) + (cap_r * sel_r_liner);
        int32_t in_l;
        int32_t in_r;

        /* run on every input frame*/
        if (filt) {
            mix_l = (int32_t) lrint(gus_record_aa_step(gus, 0, (double) mix_l));
            mix_r = (int32_t) lrint(gus_record_aa_step(gus, 1, (double) mix_r));
        }

        in_l = GUS_RECORD_CLAMP(mix_l * iw_input_gain_vols_4bits[gain_l]);
        in_r = GUS_RECORD_CLAMP(mix_r * iw_input_gain_vols_4bits[gain_r]);

        /* start new device change with first frame in interpolartor queue */
        if (!gus->record_prev_valid_mic) {
            gus->record_prev_l_mic     = in_l;
            gus->record_prev_r_mic     = in_r;
            gus->record_prev_valid_mic = 1;
        }

        /* phase ticks this forward, while-loop for new samples so they arent dropped */
        gus->record_phase_mic += rate;
        while (gus->record_phase_mic >= denom) {
            int32_t out_l;
            int32_t out_r;

            gus->record_phase_mic -= denom; /* denom tracks input frame vs emitted frame , (rate - phase) / rate */

            if (interp) {

                const int32_t num = rate - gus->record_phase_mic;

                out_l = gus->record_prev_l_mic
                        + (int32_t) ((((int64_t) (in_l - gus->record_prev_l_mic)) * num) / rate);
                out_r = gus->record_prev_r_mic
                        + (int32_t) ((((int64_t) (in_r - gus->record_prev_r_mic)) * num) / rate);
            } else {
                out_l = in_l;
                out_r = in_r;
            }

            gus->record_buffer[gus->record_pos_write_mic]                = (int16_t) out_l;
            gus->record_buffer[(gus->record_pos_write_mic + 1) & 0xffff] = (int16_t) out_r;

            gus->record_pos_write_mic = (gus->record_pos_write_mic + 2) & 0xffff;
        }

        gus->record_prev_l_mic = in_l;
        gus->record_prev_r_mic = in_r;
    }
}

static void
iw_record_aa_design(ad1848_t *ad1848, int out_rate, int in_rate)
{
    const double fc    = (GUS_RECORD_AA_NYQ * 0.5) * ((double) out_rate);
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
iw_record_aa_step(ad1848_t *ad1848, int ch, double x)
{
    const double y = (ad1848->record_aa_b0_mic * x) + ad1848->record_aa_z1_mic[ch];

    ad1848->record_aa_z1_mic[ch] = (ad1848->record_aa_b1_mic * x) - (ad1848->record_aa_a1_mic * y)
                                + ad1848->record_aa_z2_mic[ch];
    ad1848->record_aa_z2_mic[ch] = (ad1848->record_aa_b2_mic * x) - (ad1848->record_aa_a2_mic * y);

    return y;
}

/* The InterWave's synthesizer goes into the codec where the AUX1 pins are
   (I17 bit 1), and the codec's ADC can record it there or from the mixer's
   output. These are its words for the ADC, frame by frame. The ADC has a
   filter of its own: a real UltraSound PnP records tones level to 0.45 of
   the record rate, 3.6 dB down at 0.494 of it and 80 dB down from 0.55 on
   (AMD's data sheet: passband to 0.45, stopband from 0.55). So at a record
   rate below the frame rate the words go through a filter of that shape on
   their way; at a higher one they are interpolated as for the sound source;
   at the frame rate the ADC gets them as they are. */
static void
gus_iw_aux1_frame(gus_t *gus)
{
    /* kept while the codec records only: nothing of an earlier recording is
       in the filter when one starts */
    if (!gus->aux1_kept) {
        memset(gus->aux1_hist, 0x00, sizeof(gus->aux1_hist));
        gus->aux1_kept = 1;
    }
    gus->aux1_hist[0][gus->aux1_pos] = gus->aux1_hist[0][gus->aux1_pos + GUS_AUX1_TAPS] = (float) gus->out_l;
    gus->aux1_hist[1][gus->aux1_pos] = gus->aux1_hist[1][gus->aux1_pos + GUS_AUX1_TAPS] = (float) gus->out_r;

    gus->aux1_pos = (gus->aux1_pos + 1) % GUS_AUX1_TAPS;
}

/* The filter for the record and frame rates of now. */
static void
gus_iw_aux1_filter(gus_t *gus)
{
    const uint64_t rec = gus->ad1848.iw_mode3 ? gus->ad1848.rec_timer_latch : gus->ad1848.timer_latch;

    if ((rec != gus->aux1_rec_latch) || (gus->samp_latch != gus->aux1_frame_latch)) {
        /* the record rate over the frame rate */
        const double ratio = (rec != 0) ? ((double) gus->samp_latch / (double) rec) : 1.0;

        gus->aux1_rec_latch   = rec;
        gus->aux1_frame_latch = gus->samp_latch;
        if ((rec == gus->samp_latch) || (rec == 0))
            gus->aux1_taps = 0;
        else if (ratio > 1.0) {
            gus->aux1_taps = SOUND_RESAMPLE_TAPS;
            sound_resample_design(gus->aux1_fir, gus->aux1_taps, 20500.0 / 44100.0);
        } else {
            /* a tenth of the record rate from level to nothing */
            gus->aux1_taps = 2 * (int) ceil(25.0 / ratio);
            if (gus->aux1_taps > GUS_AUX1_TAPS)
                gus->aux1_taps = GUS_AUX1_TAPS;
            sound_resample_design(gus->aux1_fir, gus->aux1_taps, 0.5 * ratio);
        }
    }
}

/* What is on the codec's AUX1 input now, for its ADC: a word of the
   synthesizer is the same number in a recording of a real UltraSound PnP. */
static void
gus_iw_aux1_in(void *priv, double *l, double *r)
{
    gus_t *gus = (gus_t *) priv;
    double at  = 1.0;
    int    from;

    *l = *r = 0.0;
    if (!(gus->ad1848.regs[17] & 0x02))
        return;

    gus_iw_aux1_filter(gus);
    /* the last aux1_taps words, the oldest first */
    from = gus->aux1_pos + GUS_AUX1_TAPS - gus->aux1_taps;
    if (gus->aux1_taps == 0) {
        *l = (double) gus->aux1_hist[0][gus->aux1_pos + GUS_AUX1_TAPS - 1];
        *r = (double) gus->aux1_hist[1][gus->aux1_pos + GUS_AUX1_TAPS - 1];
        return;
    }

    /* how far the frame of the newest word has got */
    if (gus->frame_latch != 0) {
        const uint128_t due = ((uint128_t) gus->samp_timer.ts_integer << 32) | gus->samp_timer.ts_frac;
        const uint128_t now = timer_get_now_u64();

        at = (due > now) ? (1.0 - ((double) (due - now) / (double) gus->frame_latch)) : 1.0;
        if (at < 0.0)
            at = 0.0;
    }
    *l = (double) sound_resample_with(gus->aux1_fir, gus->aux1_taps, &gus->aux1_hist[0][from], at);
    *r = (double) sound_resample_with(gus->aux1_fir, gus->aux1_taps, &gus->aux1_hist[1][from], at);
}

static void
iw_put_buffer(int16_t *host, int16_t *line, int len, void *priv)
{
    gus_t                *gus = (gus_t *) priv;

    /* divisor is rate capture device opened at*/
    const int cap_rate = sound_backend_input_get_rate();
    const int denom    = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    int rate = 0;
    if (gus->ad1848.iw_mode3)
        rate = gus->ad1848.rec_freq;
    else
        rate = gus->ad1848.freq;

    int c;
    int gain_l;
    int gain_r;
    int sel_l_mic, sel_l_linel;
    int sel_r_mic, sel_r_liner;
    int interp;
    int filt;

    /* freq is 0 until the guest programs a rate  */
    if (rate <= 0)
        return;

    if ((denom != gus->ad1848.record_denom_mic) || (rate != gus->ad1848.record_rate_mic)) {
        gus->ad1848.record_denom_mic      = denom;
        gus->ad1848.record_rate_mic       = rate;
        gus->ad1848.record_phase_mic      = 0;
        gus->ad1848.record_prev_l_mic     = 0;
        gus->ad1848.record_prev_r_mic     = 0;
        gus->ad1848.record_prev_valid_mic = 0;

        gus->ad1848.record_aa_z1_mic[0] = 0.0;
        gus->ad1848.record_aa_z1_mic[1] = 0.0;
        gus->ad1848.record_aa_z2_mic[0] = 0.0;
        gus->ad1848.record_aa_z2_mic[1] = 0.0;
        gus->ad1848.record_aa_active_mic = 0;

#if GUS_RECORD_ANTIALIAS
        /* only when decimating */
        if (rate < denom) {
            iw_record_aa_design(&gus->ad1848, rate, denom);
            gus->ad1848.record_aa_active_mic = 1;
        }
#endif
    }

    interp = (rate != denom);
    filt   = gus->ad1848.record_aa_active_mic;

    gain_l = gus->ad1848.regs[0] & 0x0f;
    gain_r = gus->ad1848.regs[1] & 0x0f;

    sel_l_mic = sel_r_mic = 0;
    sel_l_linel = sel_r_liner = 0;

    if (gus->type == GUS_INTERWAVE) {
        sel_l_mic   = (((gus->ad1848.regs[0] & 0xc0) == 0x80) ? 1 : 0);
        sel_l_linel = (((gus->ad1848.regs[0] & 0xc0) == 0x00) ? 1 : 0);

        sel_r_mic   = (((gus->ad1848.regs[1] & 0xc0) == 0x80) ? 1 : 0);
        sel_r_liner = (((gus->ad1848.regs[1] & 0xc0) == 0x00) ? 1 : 0);
    } else { /* GUS MAX drivers only have recording gain control; the
                inputs are switched by the GF1 mix control, as on the GUS */
        sel_l_mic   = sel_r_mic = (gus->latch_enable & 0x04) ? 1 : 0;
        sel_l_linel = sel_r_liner = !(gus->latch_enable & 0x01) ? 1 : 0;
    }

    for (c = 0; c < len * 2; c += 2) {
        const int32_t cap_l = (int32_t) line[c];
        const int32_t cap_r = (int32_t) line[c + 1];

        /* mic is the host's input, mixed to mono. truncating division for dc symmetry */
        const int32_t mic = ((int32_t) host[c] + (int32_t) host[c + 1]) / 2;

        int32_t mix_l = (mic * sel_l_mic) + (cap_l * sel_l_linel);
        int32_t mix_r = (mic * sel_r_mic) + (cap_r * sel_r_liner);
        int32_t in_l;
        int32_t in_r;

        /* run on every input frame*/
        if (filt) {
            mix_l = (int32_t) lrint(iw_record_aa_step(&gus->ad1848, 0, (double) mix_l));
            mix_r = (int32_t) lrint(iw_record_aa_step(&gus->ad1848, 1, (double) mix_r));
        }

        in_l = GUS_RECORD_CLAMP(mix_l * iw_input_gain_vols_4bits[gain_l]);
        in_r = GUS_RECORD_CLAMP(mix_r * iw_input_gain_vols_4bits[gain_r]);

        /* start new device change with first frame in interpolartor queue */
        if (!gus->ad1848.record_prev_valid_mic) {
            gus->ad1848.record_prev_l_mic     = in_l;
            gus->ad1848.record_prev_r_mic     = in_r;
            gus->ad1848.record_prev_valid_mic = 1;
        }

        /* phase ticks this forward, while-loop for new samples so they arent dropped */
        gus->ad1848.record_phase_mic += rate;
        while (gus->ad1848.record_phase_mic >= denom) {
            int32_t out_l;
            int32_t out_r;

            gus->ad1848.record_phase_mic -= denom; /* denom tracks input frame vs emitted frame , (rate - phase) / rate */

            if (interp) {

                const int32_t num = rate - gus->ad1848.record_phase_mic;

                out_l = gus->ad1848.record_prev_l_mic
                        + (int32_t) ((((int64_t) (in_l - gus->ad1848.record_prev_l_mic)) * num) / rate);
                out_r = gus->ad1848.record_prev_r_mic
                        + (int32_t) ((((int64_t) (in_r - gus->ad1848.record_prev_r_mic)) * num) / rate);
            } else {
                out_l = in_l;
                out_r = in_r;
            }

            gus->ad1848.record_buffer[gus->ad1848.record_pos_write_mic]                = (int16_t) out_l;
            gus->ad1848.record_buffer[(gus->ad1848.record_pos_write_mic + 1) & 0xffff] = (int16_t) out_r;

            gus->ad1848.record_pos_write_mic = (gus->ad1848.record_pos_write_mic + 2) & 0xffff;
        }

        gus->ad1848.record_prev_l_mic = in_l;
        gus->ad1848.record_prev_r_mic = in_r;
    }
}

/* Filter users: the sources that go through the TEA6330T, each at its rate. */
enum {
    GUS_TONE_GF1 = 0,
    GUS_TONE_CODEC,
    GUS_TONE_CD
};

/* The TEA6330T's bass and treble for one channel, with filter user f. */
static double
gus_tea6330t_tone(const gus_t *gus, const int f, const int channel, double x)
{
    x = tone_shelf_iir(0, f, channel, TEA6330T_BASS_HZ, gus->tea6330t_bass[gus->bval & 0x0f], x);

    return tone_shelf_iir(1, f, channel, TEA6330T_TREBLE_HZ, gus->tea6330t_treble[gus->tval & 0x0f], x);
}

/* The InterWave's output stage, for the GF1 and the codec sources alike: the
   master volume and the TEA6330T's bass and treble, with filter user f. */
static void
gus_iw_output(const gus_t *gus, const int f, double *l, double *r)
{
    if (gus->ad1848.regs[25] & 0x80)
        *l = 0;
    else
        *l *= (iw_vols_5bits_master_gain[gus->ad1848.regs[25] & 0x1f]) / 16384.0; /* L master vol */
    if (gus->ad1848.regs[27] & 0x80)
        *r = 0;
    else
        *r *= (iw_vols_5bits_master_gain[gus->ad1848.regs[27] & 0x1f]) / 16384.0; /* R master vol */
    if (gus->cur_tea6330_addr) {
        *l = gus_tea6330t_tone(gus, f, 0, *l) * 2;
        *r = gus_tea6330t_tone(gus, f, 1, *r) * 2;
    }
}

static void
gus_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    gus_t *gus = (gus_t *) priv;
    uint8_t gf1_mute = (gus->latch_enable & 0x02) ? 1 : 0;

    filters_set_rate(GUS_TONE_GF1, (double) sound_source_get_rate(gus->src_snd));
    filters_set_rate(GUS_TONE_CD, (double) sound_stream_rate(I_CD));

    gus_update(gus);
    for (int c = 0; c < len * 2; c += 2) {
        double temp_l = 0.0;
        double temp_r = 0.0;
        if ((gus->type == GUS_CLASSIC_37) || (gus->type == GUS_MAX) || gus->daughter) {
            temp_l = (double) gus->buffer[0][c >> 1];
            temp_r = (double) gus->buffer[1][c >> 1];
            if (gus->type == GUS_MAX || gus->daughter)
                ad1848_filter_channel(&gus->ad1848, AD1848_AUX1, &temp_l, &temp_r);
            else
                gus_ics2101_filter(&gus->ics2101, GUS_ICS2101_GF1_OUT, &temp_l, &temp_r);
            if (gf1_mute)
                temp_l = temp_r = 0;
            buffer[c]     += (int32_t) temp_l;
            buffer[c + 1] += (int32_t) temp_r;
        } else if ((gus->type == GUS_INTERWAVE) && gus->dac_direct) {
            buffer[c] += (int32_t) gus->buffer[0][c >> 1];
            buffer[c + 1] += (int32_t) gus->buffer[1][c >> 1];
        } else if (gus->type == GUS_INTERWAVE) {
            /* The synthesizer's 16 bits are as loud as the codec's: on a
               real UltraSound PnP a voice at a quarter of the range is 0.25
               of the full scale of a WAV file played through the codec,
               with the synthesizer's input and the playback level of the
               codec's mixer both at 0 dB. Both come out at the source's
               full scale with the master volume at 0 dB, which is four
               times the samples here (gus_iw_output()): the GF1 cards'
               16 bits do too, and a real UltraSound PnP's line output is
               5 dB above a real GUS's for the same voice. */
            temp_l = (double) gus->buffer[0][c >> 1] / 4.0;
            temp_r = (double) gus->buffer[1][c >> 1] / 4.0;
            /* The synthesizer goes into the codec's mixer where the AUX1
               pins are, when I17 bit 1 says so: with the bit clear a real
               UltraSound PnP has nothing of it on its line output. */
            if (!(gus->ad1848.regs[17] & 0x02))
                temp_l = temp_r = 0.0;
            ad1848_filter_channel(&gus->ad1848, AD1848_AUX1, &temp_l, &temp_r);
            gus_iw_output(gus, GUS_TONE_GF1, &temp_l, &temp_r);
            /* Mixer Control bit 1 controls audio ouput for all sources on InterWave */
            if (gf1_mute)
                temp_l = temp_r = 0;
            buffer[c]     += (int32_t) temp_l;
            buffer[c + 1] += (int32_t) temp_r;
        } else if (!gf1_mute) {
            buffer[c]     += (int32_t) gus->buffer[0][c >> 1];
            buffer[c + 1] += (int32_t) gus->buffer[1][c >> 1];
        }
    }

    gus->pos = 0;
}

/* The codec of the GUS MAX, the InterWave and the daughter card has a source of
   its own, at the codec's rate. It goes through the board's output stage like
   the GF1: the mute, and on the InterWave the master volume and tone control. */
static void
gus_get_codec_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    gus_t  *gus      = (gus_t *) priv;
    uint8_t gf1_mute = (gus->latch_enable & 0x02) ? 1 : 0;

    if (!(((gus->type == GUS_MAX) && (gus->max_ctrl)) || gus->type == GUS_INTERWAVE || gus->daughter))
        return;

    filters_set_rate(GUS_TONE_CODEC, (double) sound_source_get_rate(gus->src_codec));

    ad1848_update(&gus->ad1848);
    for (int c = 0; c < len * 2; c += 2) {
        if (gus->type == GUS_INTERWAVE) {
            /* a quarter: the master volume is four times at 0 dB
               (gus_iw_output()), and the codec's full scale is the
               source's then, like the synthesizer's 16 bits */
            double temp_l = (low_fir_ad1848(0, (double) (gus->ad1848.buffer[c]))) / 4;
            double temp_r = (low_fir_ad1848(1, (double) (gus->ad1848.buffer[c + 1]))) / 4;

            gus_iw_output(gus, GUS_TONE_CODEC, &temp_l, &temp_r);
            if (gf1_mute)
                temp_l = temp_r = 0;
            buffer[c]     += (int32_t) temp_l;
            buffer[c + 1] += (int32_t) temp_r;
        } else if (!gf1_mute) {
            buffer[c]     += (int32_t) (low_fir_ad1848(0, (double) (gus->ad1848.buffer[c]))) / 2;
            buffer[c + 1] += (int32_t) (low_fir_ad1848(1, (double) (gus->ad1848.buffer[c + 1]))) / 2;
        }
    }

    gus->ad1848.pos = 0;
}

static void
gus_extreme_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    gus_t *gus = (gus_t *) priv;
    uint8_t gf1_mute = (gus->latch_enable & 0x02) ? 1 : 0;

    gus_update(gus);

    for (int c = 0; c < len * 2; c += 2) {
        double temp_l = 0.0;
        double temp_r = 0.0;
        temp_l = (double) gus->buffer[0][c >> 1] * gus->ess->mixer_ess.auxb_l;
        temp_r = (double) gus->buffer[1][c >> 1] * gus->ess->mixer_ess.auxb_r;
        temp_l *= gus->ess->mixer_ess.master_l;
        temp_r *= gus->ess->mixer_ess.master_r;
        if (gf1_mute)
            temp_l = temp_r = 0;
        buffer[c]     += (int32_t) temp_l;
        buffer[c + 1] += (int32_t) temp_r;
    }

    gus->pos = 0;
}

void
gus_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const gus_t *gus = (gus_t *) priv;
    if (gus->type == GUS_CLASSIC_37) {
        /* FIXME: No channel remapping possible with the current architecture */
        if (gus->ics2101.channels[GUS_ICS2101_CD_IN].ctrl[channel] && gus->ics2101.channels[GUS_ICS2101_MASTER].ctrl[channel])
            *buffer *= gus->ics2101.channels[GUS_ICS2101_CD_IN].level[channel] * gus->ics2101.channels[GUS_ICS2101_MASTER].level[channel];
        else
            *buffer *= 0.0;
    }
    if (gus->latch_enable & 0x02)
        *buffer *= 0.0;
}

void
gus_pnp_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const gus_t *gus = (gus_t *) priv;
    const double cd_vol = channel ? gus->ad1848.cd_vol_r : gus->ad1848.cd_vol_l;
    double       master = channel ? iw_vols_5bits_master_gain[gus->ad1848.regs[27] & 0x1f] : iw_vols_5bits_master_gain[gus->ad1848.regs[25] & 0x1f];
    double       c      = ((*buffer * cd_vol) * (master / 131072.0)) / 131072.0;

    /* CD audio comes in at the codec's AUX2 and leaves through its line
       output, as all sources do: the tone control is after that. */
    if (gus->cur_tea6330_addr)
        c = gus_tea6330t_tone(gus, GUS_TONE_CD, channel, c);

    *buffer = c;
}

/* Line In into the output mix, at CD audio's scale on each board. On the
   GF1 boards the mix control register gates it (bit 0 disables the line
   in, bit 1 the line out), with the 3.7's ICS2101 line and master
   attenuators after it; the MAX (with the same gates) takes it through its
   CS4231's line input
   (I18/I19; the GF1 has AUX1, CD audio AUX2), the InterWave through its
   codec's line input and master (I25/I27), the Extreme and ViperMAX
   through the ES1688 mixer's line volume and master. */
static void
gus_line_gain(void *priv, double *l, double *r)
{
    const gus_t *gus = (const gus_t *) priv;

    if (gus->ess != NULL) {
        *l = (gus->ess->mixer_ess.line_l * gus->ess->mixer_ess.master_l) / 3.0;
        *r = (gus->ess->mixer_ess.line_r * gus->ess->mixer_ess.master_r) / 3.0;
        return;
    }

    switch (gus->type) {
        case GUS_INTERWAVE:
            ad1848_line_gain((void *) &gus->ad1848, l, r);
            *l = (*l * iw_vols_5bits_master_gain[gus->ad1848.regs[25] & 0x1f]) / 262144.0;
            *r = (*r * iw_vols_5bits_master_gain[gus->ad1848.regs[27] & 0x1f]) / 262144.0;
            return;

        case GUS_MAX:
            /* Line out disable mutes the codec too, as for CD audio. */
            if (gus->latch_enable & 0x03)
                *l = *r = 0.0;
            else
                ad1848_line_gain((void *) &gus->ad1848, l, r);
            return;

        default:
            break;
    }

    *l = *r = (gus->latch_enable & 0x03) ? 0.0 : 1.0;
    if (gus->type == GUS_CLASSIC_37) {
        for (int c = 0; c < 2; c++) {
            const ics2101_chan_t *line   = &gus->ics2101.channels[GUS_ICS2101_LINE_IN];
            const ics2101_chan_t *master = &gus->ics2101.channels[GUS_ICS2101_MASTER];

            if (line->ctrl[c] && master->ctrl[c])
                *(c ? r : l) *= line->level[c] * master->level[c];
            else
                *(c ? r : l) = 0.0;
        }
    }
}

static void
gus_input_msg(void *priv, uint8_t *msg, uint32_t len)
{
    gus_t  *gus = (gus_t *) priv;

    if (gus->sysex)
        return;

    if (gus->uart_in) {
        gus->midi_status |= MIDI_INT_RECEIVE;

        for (uint32_t i = 0; i < len; i++) {
            gus->midi_queue[gus->midi_w++] = msg[i];
            gus->midi_w &= 63;
            gus->midi_used++;
        }

        gus_midi_update_int_status(gus);
    }
}

static int
gus_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int abort)
{
    gus_t   *gus = (gus_t *) priv;

    if (abort) {
        gus->sysex = 0;
        return 0;
    }
    gus->sysex = 1;
    for (uint32_t i = 0; i < len; i++) {
        if (gus->midi_used >= 63)
            return (len - i);
        gus->midi_queue[gus->midi_w++] = buffer[i];
        gus->midi_w &= 63;
        gus->midi_used++;
    }
    gus->sysex = 0;
    return 0;
}

static int
gus_input_remain(void *priv)
{
    gus_t   *gus = (gus_t *) priv;

    return (64 - gus->midi_used);
}

static void
gus_relocate_base(void *priv)
{
    gus_t   *gus = (gus_t *) priv;

    io_removehandler(gus->base, 0x0010, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_removehandler(0x0102 + gus->base, 0x000e, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_removehandler(0x0506 + gus->base, 0x0001, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_removehandler(0x0388, 0x0002, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);

    gus->base = gus->gus_new_base;

    io_sethandler(gus->base, 0x0010, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_sethandler(0x0102 + gus->base, 0x000e, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_sethandler(0x0506 + gus->base, 0x0001, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_sethandler(0x0388, 0x0002, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
}

static void
gus_reloc_write(uint16_t addr, uint8_t val, void *priv)
{
    gus_t   *gus          = (gus_t *) priv;
    uint16_t cur_gpo_port = gus->ess->dsp.sb_addr + 7;

    switch (gus->gus_reloc_state) {
        case 0:
            if (addr == cur_gpo_port)
                gus->gus_reloc_latch = val;
            else if (addr == 0x201) {
                gus->gus_new_base = 0x200 + ((gus->gus_reloc_latch & 0x02) ? 0x40 : 0);
                if ((gus->gus_reloc_latch == 0x00) || (gus->gus_reloc_latch == 0x02))
                    gus->gus_reloc_state++;
            }
            break;
        case 1:
            if (addr == cur_gpo_port)
                gus->gus_reloc_latch = val;
            else if (addr == 0x201) {
                gus->gus_new_base |= ((gus->gus_reloc_latch & 0x02) ? 0x20 : 0);
                gus->gus_reloc_state++;
            }
            break;
        case 2:
            if (addr == cur_gpo_port) {
                if (val & 0x02)
                    gus->gus_new_base |= 0x10;
                if (val & 0x01)
                    gus_relocate_base(gus);
                gus->gus_reloc_state = 0;
            }
            break;
    }
}

void
tea6330_write(uint16_t addr, uint8_t val, void *priv)
{
    gus_t    *gus = (gus_t *) priv;

    /* bit 1 = data, bit 0 = clock */

    i2c_gpio_set(gus->i2c, val & 0x01, (val & 0x02) >> 1);

    gus->bval = gus->tea6330t_data[2];
    gus->tval = gus->tea6330t_data[3];

    gus_log(gus->log, "TEA6330T I2C write, current treble = %02X, current bass = %02X\n", gus->tval, gus->bval);
}

uint8_t
tea6330_read(uint16_t addr, void *priv)
{
    gus_t    *gus = (gus_t *) priv;
    uint8_t val = 0xff;

    val &= i2c_gpio_get_scl(gus->i2c) ? 0xff : 0xfe;
    val &= i2c_gpio_get_sda(gus->i2c) ? 0xff : 0xfd;


    return val;
}

/* A word written to the InterWave's ports at 3X0 to 3X7. The chip is a
   16-bit device at 3X4 and takes a word there in one cycle: the register
   gets both bytes, and the byte held from a write to 3X4 alone stays what
   it was. A real UltraSound PnP, in both of its modes: a byte 56h to 3X4,
   then a word 1234h and a byte 9Ah to 3X5 leave 9A56h in the register. A
   word at another port is two bytes, as it is at every port of a GF1 card
   with its 8-bit data bus (there the word leaves its low byte behind, and
   the same sequence gives 9A34h). */
static void
gus_iw_writew(uint16_t addr, uint16_t val, void *priv)
{
    gus_t        *gus  = (gus_t *) priv;
    const uint8_t held = gus->data_lo;

    gus_write(addr, val & 0xff, priv);
    if ((addr & 0x00f) != 0x007)
        gus_write(addr + 1, val >> 8, priv);
    if ((addr & 0xf0f) == 0x304)
        gus->data_lo = held;
}

static void
gus_pnp_config_changed(const uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    gus_t    *gus = (gus_t *) priv;

    switch(ld) {
        case 0: /* Synth/Codec */
            if (gus->cur_p2xr_addr) {
                io_removehandler(gus->cur_p2xr_addr, 0x10, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
                gus->cur_p2xr_addr = 0;
            }

            if (gus->cur_p3xr_addr) {
                io_removehandler(gus->cur_p3xr_addr, 0x08, gus_read, NULL, NULL, gus_write, gus_iw_writew, NULL, gus);
                gus->cur_p3xr_addr = 0;
            }

            if (gus->cur_codec_addr) {
                io_removehandler(gus->cur_codec_addr, 4, ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &gus->ad1848);
                gus->cur_codec_addr = 0;
            }

            gus->cur_irq1 = 0;
            gus->cur_irq2 = 0;
            gus->cur_dma1 = 0;
            gus->cur_dma2 = 0;
            gus->irq      = -1;
            gus->irq_midi = -1;
            ad1848_setirq(&gus->ad1848, 0);
            ad1848_setdma(&gus->ad1848, 0);
            ad1848_setdma2(&gus->ad1848, 0);

            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED) {
                    gus->cur_p2xr_addr = config->io[0].base;
                    gus_log(gus->log, "Updating InterWave P2XR I/O port to %04X\n", gus->cur_p2xr_addr);
                    io_sethandler(gus->cur_p2xr_addr, 0x10, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
                }
                if (config->io[1].base != ISAPNP_IO_DISABLED) {
                    gus->cur_p3xr_addr = config->io[1].base;
                    gus_log(gus->log, "Updating InterWave P3XR I/O port to %04X\n", gus->cur_p3xr_addr);
                    io_sethandler(gus->cur_p3xr_addr, 0x08, gus_read, NULL, NULL, gus_write, gus_iw_writew, NULL, gus);
                }
                if (config->io[2].base != ISAPNP_IO_DISABLED) {
                    gus->cur_codec_addr = config->io[2].base;
                    gus_log(gus->log, "Updating InterWave Codec I/O port to %04X\n", gus->cur_codec_addr);
                    io_sethandler(gus->cur_codec_addr, 4, ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &gus->ad1848);
                }
                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED) {
                    gus->cur_irq1 = config->irq[0].irq;
                    gus->irq      = gus->cur_irq1;
                    gus->irq_midi = gus->irq;
                    gus_log(gus->log, "Updating InterWave IRQ to %i\n", gus->cur_irq1);
                    ad1848_setirq(&gus->ad1848, gus->irq);
                }
                /* The device's second IRQ is channel 2, the MIDI port's:
                   a real UltraSound PnP set up with IRQ 7 and IRQ 11 has
                   its MIDI interrupt on 11 and the rest on 7. */
                if (config->irq[1].irq != ISAPNP_IRQ_DISABLED) {
                    gus->cur_irq2 = config->irq[1].irq;
                    gus->irq2     = gus->cur_irq2;
                    gus->irq_midi = gus->cur_irq2;
                    gus_log(gus->log, "Updating InterWave IRQ 2 to %i\n", gus->cur_irq2);
                }
                if (config->dma[0].dma != ISAPNP_DMA_DISABLED) {
                    gus->cur_dma1 = config->dma[0].dma;
                    gus->dma      = gus->cur_dma1;
                    gus_log(gus->log, "Updating InterWave Synth/Codec Record DMA to %i\n", gus->cur_dma1);
                    ad1848_setdma2(&gus->ad1848, gus->dma);
                }
                if (config->dma[1].dma != ISAPNP_DMA_DISABLED) {
                    gus->cur_dma2 = config->dma[1].dma;
                    gus->dma2     = gus->cur_dma2;
                    gus_log(gus->log, "Updating InterWave Codec Playback DMA to %i\n", gus->cur_dma2);
                    ad1848_setdma(&gus->ad1848, gus->dma2);
                }
            }
            /* What the GF1's interrupt and DMA control registers (2xB)
               read: the configured lines in the GF1's codes, and nothing
               in bits 7 and 6. A real UltraSound PnP reads 24h with both
               IRQs on 7, 2Ch with the second on 11, and 2Dh for DMA 7. */
            uint8_t old_udci = gus->dma_ctrl & 0xc0;
            uint8_t old_uici = gus->irq_ctrl & 0xc0;
            uint8_t new_irq1 = 0;
            uint8_t new_irq2 = 0;
            uint8_t new_dma1 = 0;
            uint8_t new_dma2 = 0;
            for (uint8_t code = 1; code < 8; code++) {
                if ((gus->irq == gus_gf1_irqs[code]) || ((gus->irq == 9) && (code == 1)))
                    new_irq1 = code;
                if ((gus->irq_midi == gus_midi_irqs[code]) || ((gus->irq_midi == 9) && (code == 1)))
                    new_irq2 = code;
            }
            switch (gus->dma) {
                case 1:
                    new_dma1 = 1;
                    break;
                case 3:
                    new_dma1 = 2;
                    break;
                case 5:
                    new_dma1 = 3;
                    break;
                case 6:
                    new_dma1 = 4;
                    break;
                case 7:
                    new_dma1 = 5;
                    break;
                case 0:
                    new_dma1 = 6;
                    break;
            }
            switch (gus->dma2) {
                case 1:
                    new_dma2 = 1;
                    break;
                case 3:
                    new_dma2 = 2;
                    break;
                case 5:
                    new_dma2 = 3;
                    break;
                case 6:
                    new_dma2 = 4;
                    break;
                case 7:
                    new_dma2 = 5;
                    break;
                case 0:
                    new_dma2 = 6;
                    break;
            }
            gus->dma_ctrl = old_udci | (new_dma2 << 3) | new_dma1;
            gus->irq_ctrl = old_uici | (new_irq2 << 3) | new_irq1;
            break;
        case 1: /* IDE CD-ROM */
            if (gus->iw_atapi)
                ide_pnp_config_changed(0, config, (void *) 3);
            break;
        case 2: /* Gameport */
            gameport_remap(gus->gameport, (config->activate && (config->io[0].base != ISAPNP_IO_DISABLED)) ? config->io[0].base : 0);
            break;
        case 3: /* Adlib/SB */
            if (gus->cur_adlib_addr) {
                io_removehandler(gus->cur_adlib_addr, 2, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
                gus->cur_adlib_addr = 0;
            }
            gus->cur_sb_irq = 0;
            gus->cur_sb_dma = 0;
            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED) {
                    gus->cur_adlib_addr = config->io[0].base;
                    gus_log(gus->log, "Updating InterWave Adlib I/O port to %04X\n", gus->cur_adlib_addr);
                    io_sethandler(gus->cur_adlib_addr, 2, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
                }
                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED) {
                    gus->cur_sb_irq = config->irq[0].irq;
                    if (gus->cur_irq2 == 0) {
                        gus->cur_irq2 = gus->cur_sb_irq;
                        gus->irq2 = gus->cur_sb_irq;
                    }
                    gus_log(gus->log, "Updating InterWave SB IRQ to %i\n", gus->cur_sb_irq);
                }
                if (config->dma[0].dma != ISAPNP_DMA_DISABLED) {
                    gus->cur_sb_dma = config->dma[0].dma;
                    gus_log(gus->log, "Updating InterWave SB DMA to %i\n", gus->cur_sb_dma);
                }
            }
            break;
        case 4: /* MPU401 */
            if (gus->cur_mpu_addr)
                gus->cur_mpu_addr = 0;
            gus->cur_mpu_irq = 0;
            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED) {
                    gus->cur_mpu_addr = config->io[0].base;
                    gus_log(gus->log, "Updating InterWave MPU401 I/O port to %04X\n", gus->cur_mpu_addr);
                }
                if (config->irq[0].irq != ISAPNP_IRQ_DISABLED) {
                    gus->cur_mpu_irq = config->irq[0].irq;
                    gus_log(gus->log, "Updating InterWave MPU401 IRQ to %i\n", gus->cur_mpu_irq);
                }
            }
            break;
        case 5: /* TEA6330T Tone Control (Compaq/STB UltraSound 32) */
            if (gus->cur_tea6330_addr) {
                io_removehandler(gus->cur_tea6330_addr, 1, tea6330_read, NULL, NULL, tea6330_write, NULL, NULL, gus);
                gus->cur_tea6330_addr = 0;
            }
            if (config->activate) {
                if (config->io[0].base != ISAPNP_IO_DISABLED) {
                    gus->cur_tea6330_addr = config->io[0].base;
                    io_sethandler(gus->cur_tea6330_addr, 1, tea6330_read, NULL, NULL, tea6330_write, NULL, NULL, gus);
                }
            }
            break;
        default:
            break;
    }


}

static void
gus_reset(void *priv)
{
    gus_t   *gus = (gus_t *) priv;
    int      c;

    if (gus == NULL)
        return;

    memset(gus->ram, 0x00, (gus->gus_end_ram));

    /* the InterWave's memory configuration as after power-on: one bank of
       256 KB (a real UltraSound PnP reads 0000h from 52h then) */
    gus->lmc_dma_conf = 0;
    gus_iw_map_ram(gus);

    gus->synth_global = 0;
    gus_iw_power_on(gus);

    for (c = 0; c < 32; c++) {
        gus->ctrl[c]  = 1;
        gus->rctrl[c] = 1;
        gus->rfreq[c] = 63 * 512;
    }

    gus->out_l       = 0;
    gus->out_r       = 0;
    gus->still       = 0;
    gus->frame_wr    = 0;
    gus->frame_rd    = 0;
    gus->frame_hpos  = 0;
    gus->frame_same  = 0;
    gus->frame_phase = 0.0;
    gus->out_at      = 0;
    gus->out_live    = 0;
    gus->out_next    = 0.0;
    memset(gus->out_add, 0x00, sizeof(gus->out_add));
    memset(gus->out_settle, 0x00, sizeof(gus->out_settle));
    memset(gus->out_base, 0x00, sizeof(gus->out_base));
    memset(gus->out_word, 0x00, sizeof(gus->out_word));
    memset(gus->lowcut_in, 0x00, sizeof(gus->lowcut_in));
    memset(gus->lowcut_out, 0x00, sizeof(gus->lowcut_out));
    memset(gus->frame_hist, 0x00, sizeof(gus->frame_hist));
    memset(gus->frame_hist_latch, 0x00, sizeof(gus->frame_hist_latch));

    gus->voices     = 14;
    gus->gus_avoice = 0xcd;

    gus_update_samp_rate(gus);

    gus->t1l = gus->t2l = 0xff;

    gus->global = 0;
    gus->addr = 0;
    gus->dmaaddr = 0;
    gus->voice = 0;
    memset(gus->start, 0x00, sizeof(gus->start));
    memset(gus->end, 0x00, sizeof(gus->end));
    memset(gus->cur, 0x00, sizeof(gus->cur));
    memset(gus->startx, 0x00, sizeof(gus->startx));
    memset(gus->endx, 0x00, sizeof(gus->endx));
    memset(gus->curx, 0x00, sizeof(gus->curx));
    memset(gus->rstart, 0x00, 32 * sizeof(int));
    memset(gus->rend, 0x00, 32 * sizeof(int));
    memset(gus->rcur, 0x00, 32 * sizeof(int));
    memset(gus->freq, 0x00, 32 * sizeof(uint16_t));
    memset(gus->pan_r, 0x00, 32 * sizeof(int));
    gus->t1on = 0;
    gus->t2on = 0;
    gus->tctrl = 0;
    gus->t1 = 0;
    gus->t2 = 0;
    gus->irqstatus = 0;
    gus->irqstatus2 = 0;
    gus->adcommand = 0;
    memset(gus->waveirqs, 0x00, 32 * sizeof(int));
    memset(gus->rampirqs, 0x00, 32 * sizeof(int));
    gus->dmactrl = 0;

    gus->uart_out = 1;

    gus->sb_2xa = 0;
    gus->sb_2xc = 0;
    gus->sb_2xe = 0;
    gus->sb_ctrl = 0;
    gus->sb_nmi = 0;

    gus->joy_trim = 29;
    gus->reg_ctrl = 0;

    gus->ad_status = 0;
    gus->ad_data = 0;
    gus->ad_timer_ctrl = 0;

    gus->midi_ctrl = 0;
    midi_tx_reset(&gus->midi_tx);
    gus->midi_status = 0;
    memset(gus->midi_queue, 0x00, 64 * sizeof(uint8_t));
    gus->midi_data = 0;
    gus->midi_r = 0;
    gus->midi_w = 0;
    gus->midi_used = 0;
    gus->uart_in = 0;
    gus->sysex = 0;

    gus->midi_held      = 0;
    gus->midi_loop_used = 0;

    gus->irq_wave     = 0;
    gus->irq_ramp     = 0;
    gus->irq_voice    = 0;
    gus->irq_wave_ack = 0;
    gus->irq_ramp_ack = 0;

    gus->gp1_in = 0;
    gus->gp1_out = 0;
    gus->gp2_in = 0;
    gus->gp2_out = 0;
    gus->gp1_addr = 0;
    gus->gp2_addr = 0;

    gus->usrr = 0;

    gus->max_ctrl = 0;

    gus->irq_state = 0;
    gus->midi_irq_state = 0;

    for (int i = 0; i < GUS_ICS2101_MAX; i++) {
        gus->ics2101.channels[i].level[0] = gus->ics2101.channels[i].level[1] = 1.0;
        gus->ics2101.channels[i].ctrl[0] = 1;
        gus->ics2101.channels[i].ctrl[1] = 2;
        gus->ics2101.channels[i].pan = 7;
    }

    if (gus->type == GUS_INTERWAVE) {
        gus->compat   = 0x1f;
        gus->dec_ctrl = 0x7f;
        gus->mpu401b  = 0x30;
    }

    /* what the voices, the IRQ latch and the data ports keep between writes */
    gus->reset = 0;
    memset(gus->rrate, 0x00, sizeof(gus->rrate));
    memset(gus->lfo_freq, 0x00, sizeof(gus->lfo_freq));
    memset(gus->lfo_vol, 0x00, sizeof(gus->lfo_vol));
    memset(gus->effects_accum, 0x00, sizeof(gus->effects_accum));
    memset(gus->effects_sum, 0x00, sizeof(gus->effects_sum));
    memset(gus->cur_half, 0x00, sizeof(gus->cur_half));
    gus->irq_wave = gus->irq_ramp = 0;
    gus->irq_wave_ack = gus->irq_ramp_ack = 0;
    gus->irq_voice = gus->irq_ack_voice = 0;
    gus->irqnext                        = 0;
    gus->data_lo                        = 0;
    gus->voice_autoinc                  = 0;
    gus->sb_2xc_toggle                  = 0;
    /* the general purpose registers are nowhere until their addresses
       are written again */
    if (gus->cur_gp1)
        io_removehandler(gus->cur_gp1, 0x0001, gus_gp_read, NULL, NULL, gus_gp_write, NULL, NULL, gus);
    if (gus->cur_gp2)
        io_removehandler(gus->cur_gp2, 0x0001, gus_gp_read, NULL, NULL, gus_gp_write, NULL, NULL, gus);
    gus->cur_gp1 = gus->cur_gp2 = 0;

    gus_update_int_status(gus);
}

void *
gus_init(UNUSED(const device_t *info))
{
    int     c;
    double  gain;
    double  attenuation;
    uint8_t gus_ram = device_get_config_int("gus_ram");
    gus_t  *gus     = calloc(1, sizeof(gus_t));

    gus->log = log_open("GUS");

    /* No IRQ until the IRQ latch selects one. */
    gus->irq      = -1;
    gus->irq_midi = -1;

    if (gus_ram == 3)
        gus->gus_end_ram = 768 * 1024;
    else
        gus->gus_end_ram = 1 << (18 + gus_ram);
    gus->ram         = (uint8_t *) calloc(1, gus->gus_end_ram);

    for (c = 0; c < 32; c++) {
        gus->ctrl[c]  = 1;
        gus->rctrl[c] = 1;
        gus->rfreq[c] = 63 * 512;
    }

    gus->voices     = 14;
    gus->gus_avoice = 0xcd;

    gus_update_samp_rate(gus);

    gus->t1l = gus->t2l = 0xff;

    gus->uart_out = 1;

    gus->type = info->local;

    gus->jumper = 0x06;

    for (int i = 0; i < GUS_ICS2101_MAX; i++) {
        gus->ics2101.channels[i].level[0] = gus->ics2101.channels[i].level[1] = 1.0;
        gus->ics2101.channels[i].ctrl[0] = 1;
        gus->ics2101.channels[i].ctrl[1] = 2;
        gus->ics2101.channels[i].pan = 7;
    }

    gus->base = device_get_config_hex16("base");

    io_sethandler(gus->base, 0x0010, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    if (gus->type != GUS_ACE)
        io_sethandler(0x0100 + gus->base, 0x0002, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_sethandler(0x0102 + gus->base, 0x000e, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_sethandler(0x0506 + gus->base, 0x0001, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    io_sethandler(0x0388, 0x0002, gus_read, NULL, NULL, gus_write, NULL, NULL, gus);
    if (gus->type == GUS_CLASSIC && device_get_config_int("gameport"))
        gus->gameport = gameport_add(&gameport_201_device);
    else if (gus->type != GUS_ACE) {
        gus->gameport = gameport_add(&gameport_pnp_1io_device);
        gameport_remap(gus->gameport, 0x201);
    }

    if (gus->type == GUS_CLASSIC_37) {
        /* Precalculate the attenuation table for ICS2101 */
        for (int i = 0; i < 128; i++) {
            gain = (127 - i) * -0.5;
            if (i < 16)
                for (int j = 0; j < (16 - i); j++)
                    gain += -0.5 - 0.13603 * (j + 1);
            ics2101_att[i] = pow(10.0, gain / 20.0);
        }

    }
    if (gus->type <= GUS_CLASSIC_37 && !device_get_config_int("daughter"))
        sound_set_cd_audio_filter(gus_filter_cd_audio, gus);

    if (gus->type == GUS_MAX) {
        ad1848_init(&gus->ad1848, AD1848_TYPE_CS4231);
        ad1848_set_cd_audio_channel(&gus->ad1848, AD1848_AUX2);
        gus->ad1848.line_reg = AD1848_LINE_IN;
        gus->cur_codec_addr = gus->base + 0x10C;
        io_sethandler(0x10C + gus->base, 4,
                      ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &gus->ad1848);
    }

    /* the 16-bit recording daughter card of the UltraSound (UltraSound SDK 2.22,
       6.4): a CS4231 at 530h, 604h, E80h or F40h with its own jumpered IRQ (3/4/5/6/7/9)
       and one 8-bit DMA channel (1-3), so no full duplex. */
    if ((gus->type <= GUS_CLASSIC_37) && device_get_config_int("daughter")) {
        const uint16_t codec_base = device_get_config_hex16("codec_base");

        gus->daughter = 1;
        ad1848_init(&gus->ad1848, AD1848_TYPE_CS4231);
        ad1848_setirq(&gus->ad1848, device_get_config_int("codec_irq"));
        ad1848_setdma(&gus->ad1848, device_get_config_int("codec_dma"));
        ad1848_setdma2(&gus->ad1848, 4);
        /* The daughterboard has its own CD audio connector that routes through the CS4231 */
        ad1848_set_cd_audio_channel(&gus->ad1848, AD1848_AUX2);
        io_sethandler(codec_base, 4,
                      ad1848_read, NULL, NULL, ad1848_write, NULL, NULL, &gus->ad1848);
    }

    midi_tx_init(&gus->midi_tx, NULL, 1, gus_midi_tx_complete, gus);
    gus->midi_rx = 0xff;
    timer_add(&gus->samp_timer, gus_poll_wave, gus, 1);
    timer_add(&gus->timer_1, gus_poll_timer_1, gus, 1);
    timer_add(&gus->timer_2, gus_poll_timer_2, gus, 1);
    timer_add(&gus->sample_timer, gus_input_poll, gus, 0);

    gus->src_snd   = sound_source_add_stream(I_NORMAL, gus_get_buffer, gus);
    sound_source_set_label(gus->src_snd, "Wavetable");
    gus->line_mon  = sound_line_monitor_add(gus_line_gain, gus);
    gus->clock     = sound_source_get_pos_ptr(gus->src_snd);
    sound_resample_init();
    gus_update_samp_rate(gus);
    if ((gus->type == GUS_MAX) || gus->daughter) {
        /* After the other sources, so that their saved gains keep their meaning. */
        gus->src_codec = sound_source_add_stream(I_NORMAL, gus_get_codec_buffer, gus);
        sound_source_set_label(gus->src_codec, "Codec");
        gus->ad1848.clock = sound_source_get_pos_ptr(gus->src_codec);
        ad1848_set_source(&gus->ad1848, gus->src_codec);
    }
    if (gus->type == GUS_MAX) {
        sound_in_add_split_handler(iw_put_buffer, gus);
        sound_in_start_input();
    } else if (gus->type <= GUS_CLASSIC_37) {
        sound_in_add_split_handler(gus_put_buffer, gus);
        if (gus->daughter)
            sound_in_add_split_handler(iw_put_buffer, gus);
        sound_in_start_input();
    }

    if ((gus->type != GUS_ACE) && (device_get_config_int("receive_input")))
        midi_in_handler(1, gus_input_msg, gus_input_sysex, gus_input_remain, gus);

    for (c = 0; c < 16; c++) {
        attenuation = 0.0;
        if (c & 0x01)
            attenuation += 1.5;
        if (c & 0x02)
            attenuation += 3.0;
        if (c & 0x04)
            attenuation += 6.0;
        if (c & 0x08)
            attenuation += 12.0;

        /* dB of amplitude, kept as a fraction: truncated, 0 to 3 dB would all give 1 */
        attenuation = pow(10, attenuation / 20);

        iw_input_gain_vols_4bits[c] = attenuation;
    }

    return gus;
}

/* The secondary IDE port is there only when enabled. */
static uint32_t
gus_extreme_ide_boards(UNUSED(const device_t *dev))
{
    return device_get_config_int("enable_ide") ? (1 << 1) : 0;
}

void *
gus_extreme_init(UNUSED(const device_t *info))
{
    int     c;
    gus_t  *gus     = calloc(1, sizeof(gus_t));

    gus->log = log_open("GUS");

    /* No IRQ until the IRQ latch selects one. */
    gus->irq      = -1;
    gus->irq_midi = -1;

    /* Init ES1688 section */
    gus->ess = calloc(1, sizeof(sb_t));

    fm_driver_get_cs(FM_ESFM, &gus->ess->opl);

    sb_dsp_set_real_opl(&gus->ess->dsp, 1);
    gus->ess->opl_pnp_addr = 0x388;

    sb_dsp_init(&gus->ess->dsp, SBPRO_DSP_301, SB_SUBTYPE_ESS_ES1688, gus->ess);
    gus->ess->es1688_rsk_enable = 1;
    sb_dsp_setaddr(&gus->ess->dsp, 0);
    sb_dsp_setirq(&gus->ess->dsp, 0);
    sb_dsp_setdma8(&gus->ess->dsp, ISAPNP_DMA_DISABLED);
    sb_dsp_setdma16_8(&gus->ess->dsp, ISAPNP_DMA_DISABLED);
    sb_dsp_setdma16_supported(&gus->ess->dsp, 0);
    ess_mixer_reset(gus->ess);

    gus->ess->mixer_enabled = 1;
    gus->ess->mixer_ess.regs[0x40] = 0x02;
    gus->ess->src_snd   = sound_source_add_stream(I_NORMAL, sb_get_buffer_ess, gus->ess);
    sound_source_set_label(gus->ess->src_snd, "Sound Blaster");
    gus->ess->dsp.clock = sound_source_get_pos_ptr(gus->ess->src_snd);
    gus->ess->src_music = sound_source_add_stream(I_MUSIC, sb_get_music_buffer_ess, gus->ess);
    if (gus->ess->opl.set_clock != NULL)
        gus->ess->opl.set_clock(gus->ess->opl.priv, sound_source_get_pos_ptr(gus->ess->src_music));
    sound_set_cd_audio_filter(ess_filter_cd_audio, gus->ess);

    /* Filter is always enabled on ES1688 */
    gus->ess->mixer_ess.input_filter = 1;
    gus->ess->mixer_ess.output_filter = 1;

    if (device_get_config_int("receive_input"))
        midi_in_handler(1, sb_dsp_input_msg, sb_dsp_input_sysex, sb_dsp_input_remain, &gus->ess->dsp);

    gus->ess->mpu = (mpu_t *) calloc(1, sizeof(mpu_t));
    /* NOTE: The MPU is initialized disabled and with no IRQ assigned.
     * It will be later initialized by the guest OS's drivers. */
    mpu401_init(gus->ess->mpu, 0, -1, M_UART, device_get_config_int("receive_input401"));
    gus->ess->mpu->tx_limit = 12; /* ES1688: 12-byte transmit FIFO, as listed in ALSA's MPU-401 driver */
    sb_dsp_set_mpu(&gus->ess->dsp, gus->ess->mpu);

    gus->ess->ess_readseq_state = 0;
    gus->ess->ess_dsp_addr      = 0;
    ess_rsk_reset(gus->ess);

    /* Init GF1 section */
    if (info->local != GUS_EXTREME) {
        uint8_t gus_ram = device_get_config_int("gus_ram");
        gus->gus_end_ram = 1 << (18 + gus_ram);
    } else
        gus->gus_end_ram = 1 << 20;
    gus->ram         = (uint8_t *) calloc(1, gus->gus_end_ram);

    for (c = 0; c < 32; c++) {
        gus->ctrl[c]  = 1;
        gus->rctrl[c] = 1;
        gus->rfreq[c] = 63 * 512;
    }

    gus->voices     = 14;
    gus->gus_avoice = 0xcd;

    gus_update_samp_rate(gus);

    gus->t1l = gus->t2l = 0xff;

    gus->uart_out = 1;

    gus->type = info->local;

    gus->jumper = 0x06;

    gus->base = 0;

    midi_tx_init(&gus->midi_tx, NULL, 1, gus_midi_tx_complete, gus);
    gus->midi_rx = 0xff;
    timer_add(&gus->samp_timer, gus_poll_wave, gus, 1);
    timer_add(&gus->timer_1, gus_poll_timer_1, gus, 1);
    timer_add(&gus->timer_2, gus_poll_timer_2, gus, 1);

    ess_calc_input_gains();

    gus->src_snd = sound_source_add_stream(I_NORMAL, gus_extreme_get_buffer, gus);
    sound_source_set_label(gus->src_snd, "Wavetable");
    gus->line_mon  = sound_line_monitor_add(gus_line_gain, gus);
    gus->clock   = sound_source_get_pos_ptr(gus->src_snd);
    sound_resample_init();
    gus_update_samp_rate(gus);
    sound_in_add_split_handler(ess_put_buffer, gus->ess);
    sound_in_start_input();

    gus->gameport = gameport_add(&gameport_pnp_1io_device);
    gameport_remap(gus->gameport, 0x201);

    /* GUS Extreme base I/O relocation is done via ES1688 GPO and joystick port writes */
    io_sethandler(0x227, 0x0001, NULL, NULL, NULL, gus_reloc_write, NULL, NULL, gus);
    io_sethandler(0x237, 0x0001, NULL, NULL, NULL, gus_reloc_write, NULL, NULL, gus);
    io_sethandler(0x247, 0x0001, NULL, NULL, NULL, gus_reloc_write, NULL, NULL, gus);
    io_sethandler(0x257, 0x0001, NULL, NULL, NULL, gus_reloc_write, NULL, NULL, gus);
    io_sethandler(0x201, 0x0001, NULL, NULL, NULL, gus_reloc_write, NULL, NULL, gus);

    /* Secondary IDE Channel */
    if (device_get_config_int("enable_ide")) {
        device_add(&ide_isa_sec_device);
        ide_set_base(1, 0x170);
        ide_set_side(1, 0x376);
        ide_set_irq(1, 0xf);
        other_ide_present++;
    }

    return gus;
}

void *
gus_pnp_init(const device_t *info)
{
    int     c;
    double  attenuation;
    uint8_t gus_ram = device_get_config_int("gus_ram");
    gus_t  *gus     = calloc(1, sizeof(gus_t));

    gus->log = log_open("GUS");

    /* No IRQ until the PnP configuration assigns one. */
    gus->irq      = -1;
    gus->irq_midi = -1;

    FILE *rom_fp;

    rom_fp = rom_fopen(IW_SAMPLE_ROM, "rb");
    if (!rom_fp)
        fatal("IWROM.ROM not found\n");

    gus->rom = calloc(1, 1048576);

    if (fread(gus->rom, 1, 1048576, rom_fp) != 1048576)
        fatal("gus_pnp_init(): Error reading data\n");
    fclose(rom_fp);

    gus->gus_end_rom = 1048576;

    if (gus_ram != 0)
        gus->gus_end_ram = 1 << 24; /* InterWave uses variable-size DRAM banks */
    else
        gus->gus_end_ram = 0;

    gus_log(gus->log, "GUS RAM initialized, end address = %08X\n", gus->gus_end_ram);

    gus->ram         = (uint8_t *) calloc(1, gus->gus_end_ram);

    for (uint16_t i = 0; i < 4; i++)
        gus->iw_bank_mask[i] = 0;
    switch (gus_ram) {
        case 0:
            break;
        case 1: /* 512KB: 256KB in banks 0/1 */
            gus->iw_bank_mask[0] = gus->iw_bank_mask[1] = 0x3ffff;
            break;
        case 2: /* 1MB: 1MB in bank 0 */
            gus->iw_bank_mask[0] = 0xfffff;
            break;
        case 3: /* 2MB: 1MB in banks 0/1 */
            gus->iw_bank_mask[0] = gus->iw_bank_mask[1] = 0xfffff;
            break;
        case 4: /* 4MB: 4MB in bank 0 */
            gus->iw_bank_mask[0] = 0x3fffff;
            break;
        case 5: /* 8MB: 4MB in banks 0/1 */
            gus->iw_bank_mask[0] = gus->iw_bank_mask[1] = 0x3fffff;
            break;
        case 6: /* 16MB: 4MB in banks 0-3 */
            gus->iw_bank_mask[0] = gus->iw_bank_mask[1] = gus->iw_bank_mask[2] = gus->iw_bank_mask[3] = 0x3fffff;
            break;
        case 8: /* 1.5MB: 256KB in banks 0/1, 1MB in bank 2 */
            gus->iw_bank_mask[0] = gus->iw_bank_mask[1] = 0x3ffff;
            gus->iw_bank_mask[2] = 0xfffff;
            break;
        case 9: /* 2.5MB: 256KB in banks 0/1, 1MB in banks 2/3 */
            gus->iw_bank_mask[0] = gus->iw_bank_mask[1] = 0x3ffff;
            gus->iw_bank_mask[2] = gus->iw_bank_mask[3] = 0xfffff;
            break;
    }
    gus_iw_map_ram(gus);

    for (c = 0; c < 32; c++) {
        gus->ctrl[c]  = 1;
        gus->rctrl[c] = 1;
        gus->rfreq[c] = 63 * 512;
    }

    for (c = 0; c < 32; c++) {
        attenuation = 0.0;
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

        /* dB of amplitude: 0 to -46.5 dB in 1.5 dB steps (InterWave programmer's guide, CLOAI/CROAI) */
        attenuation = pow(10, attenuation / 20);

        iw_vols_5bits_master_gain[c] = (attenuation * 65536);
    }

    for (c = 0; c < 16; c++) {
        attenuation = 0.0;
        if (c & 0x01)
            attenuation += 1.5;
        if (c & 0x02)
            attenuation += 3.0;
        if (c & 0x04)
            attenuation += 6.0;
        if (c & 0x08)
            attenuation += 12.0;

        /* dB of amplitude, kept as a fraction: truncated, 0 to 3 dB would all give 1 */
        attenuation = pow(10, attenuation / 20);

        iw_input_gain_vols_4bits[c] = attenuation;
    }

    gus->voices     = 14;
    gus->gus_avoice = 0xcd;

    gus_update_samp_rate(gus);

    gus->t1l = gus->t2l = 0xff;

    gus->uart_out = 1;

    gus->type = GUS_INTERWAVE;
    gus_iw_power_on(gus);

    gus->jumper = 0x06;

    gus->gameport = gameport_add(&gameport_pnp_1io_device);
    gameport_remap(gus->gameport, 0);

    gus->cur_codec_addr = 0;

    ad1848_init(&gus->ad1848, AD1848_TYPE_INTERWAVE);
    ad1848_set_cd_audio_channel(&gus->ad1848, AD1848_AUX2);
    gus->ad1848.line_reg = AD1848_LINE_IN;
    sound_set_cd_audio_filter(NULL, NULL); /* Seems to be necessary for the filter below to apply */
    sound_set_cd_audio_filter(gus_pnp_filter_cd_audio, gus);
    ad1848_setirq(&gus->ad1848, 0);
    ad1848_setdma(&gus->ad1848, 0);


    midi_tx_init(&gus->midi_tx, NULL, 1, gus_midi_tx_complete, gus);
    gus->midi_rx = 0xff;
    timer_add(&gus->samp_timer, gus_poll_wave, gus, 1);
    timer_add(&gus->timer_1, gus_poll_timer_1, gus, 1);
    timer_add(&gus->timer_2, gus_poll_timer_2, gus, 1);
    timer_add(&gus->sample_timer, gus_input_poll, gus, 0);

    gus->src_snd   = sound_source_add_stream(I_NORMAL, gus_get_buffer, gus);
    sound_source_set_label(gus->src_snd, "Wavetable");
    gus->line_mon  = sound_line_monitor_add(gus_line_gain, gus);
    gus->clock     = sound_source_get_pos_ptr(gus->src_snd);
    sound_resample_init();
    gus_update_samp_rate(gus);
    /* After the other sources, so that their saved gains keep their meaning. */
    gus->src_codec = sound_source_add_stream(I_NORMAL, gus_get_codec_buffer, gus);
    sound_source_set_label(gus->src_codec, "Codec");
    gus->ad1848.clock = sound_source_get_pos_ptr(gus->src_codec);
    ad1848_set_source(&gus->ad1848, gus->src_codec);
    gus->ad1848.aux1_in   = gus_iw_aux1_in;
    gus->ad1848.aux1_priv = gus;
    sound_in_add_split_handler(iw_put_buffer, gus);
    sound_in_start_input();

    if (device_get_config_int("receive_input"))
        midi_in_handler(1, gus_input_msg, gus_input_sysex, gus_input_remain, gus);

    uint8_t pnp_type  = info->local;
    uint8_t is_compaq = 0;

    const char *pnp_rom_file = NULL;
    uint16_t pnp_rom_len = 0;
    switch (pnp_type) {
        case IW_GUS_PNP_OLD:
            pnp_rom_len  = 504;
            pnp_rom_file = GUS_PNP_ROM;
            gus->iw_atapi = 1;
            break;
        case IW_GUS_PNP_NEW:
            pnp_rom_len  = 506;
            pnp_rom_file = GUS_PNP_ROM_N;
            gus->iw_atapi = 1;
            break;
        case IW_GUS_PNP_NOCD:
            pnp_rom_len  = 500;
            pnp_rom_file = GUS_PNP_NOCD;
            break;
        case IW_GUS_COMPAQ:
            pnp_rom_len  = 338;
            pnp_rom_file = GUS_COMPAQ_N;
            is_compaq = 1;
            break;
    }

    uint8_t *pnp_rom = NULL;
    FILE *fp = rom_fopen(pnp_rom_file, "rb");
    if (fp) {
        if (fread(gus->pnp_rom, 1, pnp_rom_len, fp) == pnp_rom_len)
            pnp_rom = gus->pnp_rom;
        fclose(fp);
    }

    gus->pnp_card = isapnp_add_card(pnp_rom, sizeof(gus->pnp_rom), gus_pnp_config_changed,
                                    NULL, NULL, NULL, gus);

    /* Add ISAPnP quaternary IDE controller */
    if (gus->iw_atapi) {
        device_add(&ide_qua_pnp_device);
        other_ide_present++;
        ide_remove_handlers(3);
    }

    gus->compat   = 0x1f;
    gus->dec_ctrl = 0x7f;
    gus->mpu401b  = 0x30;
    gus->joy_trim = 29; /* as after a reset (gus_reset()) */

    /* Compaq/STB UltraSound 32 is Rev C, other models are Rev B */
    /* NOTE: Windows NT beta drivers bluescreen on Rev C due to a bug */
    gus->iw_rev = is_compaq ? 0x20 : 0x10;

    /* Initialize TEA6330T */
    if (is_compaq) {
        gus->i2c      = i2c_gpio_init("tea6330t");
        gus->tea6330t = i2c_eeprom_init(i2c_gpio_get_bus(gus->i2c), 0x40, gus->tea6330t_data, sizeof(gus->tea6330t_data), 1);
    }

    /* Calculate bass/treble for TEA6330T */
    int8_t bass[16] = {-12, -12, -12, -12, -9, -6, -3, 0, 3, 6, 9, 12, 15, 15, 15, 15};
    int8_t treble[16] = {-12, -12, -12, -12, -9, -6, -3, 0, 3, 6, 9, 12, 12, 12, 12, 12};

    /* Gain per code (TEA6330T data sheet, tables 3 and 4), which the data
       sheet specifies at 40 Hz and 15 kHz: the shelf gain that gives it there. */
    for (c = 0; c < 16; c++) {
        gus->tea6330t_bass[c]   = tone_shelf_db_at(0, TEA6330T_BASS_HZ, 40.0, bass[c]);
        gus->tea6330t_treble[c] = tone_shelf_db_at(1, TEA6330T_TREBLE_HZ, 15000.0, treble[c]);
    }

    return gus;
}

void
gus_close(void *priv)
{
    gus_t *gus = (gus_t *) priv;

    sound_source_remove(gus->src_snd);
    sound_line_monitor_remove(gus->line_mon);
    if (gus->src_codec != NULL)
        sound_source_remove(gus->src_codec);
    if (gus->ess != NULL) {
        sound_source_remove(gus->ess->src_snd);
        sound_source_remove(gus->ess->src_music);
        free(gus->ess->mpu);
        free(gus->ess);
    }

    if (gus->log != NULL) {
        log_close(gus->log);
        gus->log = NULL;
    }

    if (gus->i2c != NULL) {
        i2c_eeprom_close(gus->tea6330t);
        i2c_gpio_close(gus->i2c);
    }

    if (gus->rom)
        free(gus->rom);
    free(gus->ram);
    free(gus);
}

static int
gus_pnp_available(void)
{
    return rom_present(GUS_PNP_ROM);
}

static int
gus_pnp_new_available(void)
{
    return rom_present(GUS_PNP_ROM_N);
}

static int
gus_pnp_nocd_available(void)
{
    return rom_present(GUS_PNP_NOCD);
}

static int
gus_pnp_compaq_available(void)
{
    return rom_present(GUS_COMPAQ_N);
}

void
gus_speed_changed(void *priv)
{
    gus_t *gus = (gus_t *) priv;

    gus_update_samp_rate(gus);

    if (((gus->type == GUS_MAX) && (gus->max_ctrl)) || gus->type == GUS_INTERWAVE || gus->daughter)
        ad1848_speed_changed(&gus->ad1848);
}

/* the 16-bit recording daughter card's jumpers (UltraSound SDK 2.22, 6.4). */
#define GUS_DAUGHTER_CONFIG                                                  \
    {                                                                        \
        .name           = "daughter",                                        \
        .description    = "16-bit recording daughter card",                  \
        .type           = CONFIG_BINARY,                                     \
        .default_string = NULL,                                              \
        .default_int    = 0,                                                 \
        .file_filter    = NULL,                                              \
        .spinner        = { 0 },                                             \
        .selection      = { { 0 } },                                         \
        .bios           = { { 0 } }                                          \
    },                                                                       \
    {                                                                        \
        .name           = "codec_base",                                      \
        .description    = "Daughter card address",                           \
        .type           = CONFIG_HEX16,                                      \
        .default_string = NULL,                                              \
        .default_int    = 0x530,                                             \
        .file_filter    = NULL,                                              \
        .spinner        = { 0 },                                             \
        .selection      = {                                                  \
            { .description = "530H", .value = 0x530 },                       \
            { .description = "604H", .value = 0x604 },                       \
            { .description = "E80H", .value = 0xe80 },                       \
            { .description = "F40H", .value = 0xf40 },                       \
            { NULL                                  }                        \
        },                                                                   \
        .bios           = { { 0 } }                                          \
    },                                                                       \
    {                                                                        \
        .name           = "codec_irq",                                       \
        .description    = "Daughter card IRQ",                               \
        .type           = CONFIG_SELECTION,                                  \
        .default_string = NULL,                                              \
        .default_int    = 5,                                                 \
        .file_filter    = NULL,                                              \
        .spinner        = { 0 },                                             \
        .selection      = {                                                  \
            { .description = "IRQ 3", .value = 3 },                          \
            { .description = "IRQ 4", .value = 4 },                          \
            { .description = "IRQ 5", .value = 5 },                          \
            { .description = "IRQ 6", .value = 6 },                          \
            { .description = "IRQ 7", .value = 7 },                          \
            { .description = "IRQ 9", .value = 9 },                          \
            { .description = ""                  }                           \
        },                                                                   \
        .bios           = { { 0 } }                                          \
    },                                                                       \
    {                                                                        \
        .name           = "codec_dma",                                       \
        .description    = "Daughter card DMA",                               \
        .type           = CONFIG_SELECTION,                                  \
        .default_string = NULL,                                              \
        .default_int    = 3,                                                 \
        .file_filter    = NULL,                                              \
        .spinner        = { 0 },                                             \
        .selection      = {                                                  \
            { .description = "DMA 1", .value = 1 },                          \
            { .description = "DMA 2", .value = 2 },                          \
            { .description = "DMA 3", .value = 3 },                          \
            { .description = ""                  }                           \
        },                                                                   \
        .bios           = { { 0 } }                                          \
    }

static const device_config_t gus_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x220,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "210H", .value = 0x210 },
            { .description = "220H", .value = 0x220 },
            { .description = "230H", .value = 0x230 },
            { .description = "240H", .value = 0x240 },
            { .description = "250H", .value = 0x250 },
            { .description = "260H", .value = 0x260 },
            { NULL                                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gus_ram",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value = 0 },
            { .description = "512 KB", .value = 1 },
            { .description = "768 KB", .value = 3 }, /* added after the others */
            { .description = "1 MB",   .value = 2 },
            { NULL                                }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gameport",
        .description    = "Enable Game port",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    GUS_DAUGHTER_CONFIG,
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
// clang-format off
};

static const device_config_t gus_v37_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x220,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "210H", .value = 0x210 },
            { .description = "220H", .value = 0x220 },
            { .description = "230H", .value = 0x230 },
            { .description = "240H", .value = 0x240 },
            { .description = "250H", .value = 0x250 },
            { .description = "260H", .value = 0x260 },
            { NULL                                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gus_ram",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "256 KB", .value = 0 },
            { .description = "512 KB", .value = 1 },
            { .description = "768 KB", .value = 3 }, /* added after the others */
            { .description = "1 MB",   .value = 2 },
            { NULL                                }
        },
        .bios           = { { 0 } }
    },
    GUS_DAUGHTER_CONFIG,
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
// clang-format off
};

static const device_config_t gus_max_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x220,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "210H", .value = 0x210 },
            { .description = "220H", .value = 0x220 },
            { .description = "230H", .value = 0x230 },
            { .description = "240H", .value = 0x240 },
            { .description = "250H", .value = 0x250 },
            { .description = "260H", .value = 0x260 },
            { NULL                                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gus_ram",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value = 1 },
            { .description = "1 MB",   .value = 2 },
            { NULL                                }
        },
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
// clang-format off
};

static const device_config_t gus_ace_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x260,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "210H", .value = 0x210 },
            { .description = "220H", .value = 0x220 },
            { .description = "230H", .value = 0x230 },
            { .description = "240H", .value = 0x240 },
            { .description = "250H", .value = 0x250 },
            { .description = "260H", .value = 0x260 },
            { NULL                                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "gus_ram",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value = 1 },
            { .description = "1 MB",   .value = 2 },
            { NULL                                }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "adlib_ports",
        .description    = "Enable Adlib ports",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
// clang-format off
};

static const device_config_t gus_vipermax_config[] = {
    {
        .name           = "gus_ram",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 2,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value = 1 },
            { .description = "1 MB",   .value = 2 },
            { NULL                                }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "enable_ide",
        .description    = "Enable IDE (secondary channel)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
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
    {
        .name           = "receive_input401",
        .description    = "Receive MIDI input (MPU-401)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gus_extreme_config[] = {
    {
        .name           = "enable_ide",
        .description    = "Enable IDE (secondary channel)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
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
    {
        .name           = "receive_input401",
        .description    = "Receive MIDI input (MPU-401)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t gus_pnp_config[] = {
    // clang-format off
    {
        .name           = "gus_ram",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = "",
        .default_int    = 1,
        .file_filter    = "",
        .spinner        = { 0 },
        .selection      = {
            { .description = "None",   .value = 0 },
            { .description = "512 KB", .value = 1 },
            { .description = "1 MB",   .value = 2 },
            { .description = "1.5 MB", .value = 8 },
            { .description = "2 MB",   .value = 3 },
            { .description = "2.5 MB", .value = 9 },
            { .description = "4 MB",   .value = 4 },
            { .description = "8 MB",   .value = 5 },
            { .description = "16 MB",  .value = 6 },
            { NULL                                }
        },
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
};

static const device_config_t gus_pnp_compaq_config[] = {
    // clang-format off
    {
        .name           = "gus_ram",
        .description    = "Memory size",
        .type           = CONFIG_SELECTION,
        .default_string = "",
        .default_int    = 2,
        .file_filter    = "",
        .spinner        = { 0 },
        .selection      = {
            { .description = "512 KB", .value = 1 },
            { .description = "1 MB",   .value = 2 },
            { .description = "4 MB",   .value = 4 },
            { NULL                                }
        },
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
};

// clang-format on

const device_t gus_device = {
    .name          = "Gravis UltraSound",
    .internal_name = "gus",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = GUS_CLASSIC,
    .init          = gus_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = NULL,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_config
};

const device_t gus_v34_device = {
    .name          = "Gravis UltraSound (rev 3.4)",
    .internal_name = "gusv34",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = GUS_CLASSIC_34,
    .init          = gus_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = NULL,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_v37_config
};

const device_t gus_v37_device = {
    .name          = "Gravis UltraSound (rev 3.7)",
    .internal_name = "gusv37",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = GUS_CLASSIC_37,
    .init          = gus_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = NULL,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_v37_config
};

const device_t gus_max_device = {
    .name          = "Gravis UltraSound MAX",
    .internal_name = "gusmax",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = GUS_MAX,
    .init          = gus_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = NULL,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_max_config
};

const device_t gus_ace_device = {
    .name          = "Gravis UltraSound ACE",
    .internal_name = "gusace",
    .flags         = DEVICE_ISA16,
    .local         = GUS_ACE,
    .init          = gus_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = NULL,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_ace_config
};

const device_t gus_extreme_device = {
    .name          = "Gravis UltraSound Extreme",
    .internal_name = "gusextreme",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = GUS_EXTREME,
    .init          = gus_extreme_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = NULL,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_extreme_config,
    .short_name    = "GUS Extreme",
    .ide_boards    = gus_extreme_ide_boards
};

const device_t gus_vipermax_device = {
    .name          = "Synergy ViperMAX",
    .internal_name = "gusvipermax",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = GUS_VIPERMAX,
    .init          = gus_extreme_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = NULL,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .alias         = "Synergy UltraSound VIP/Extreme",
    .config        = gus_vipermax_config,
    .short_name    = "ViperMAX",
    .ide_boards    = gus_extreme_ide_boards
};

const device_t gus_pnp_device = {
    .name          = "Gravis UltraSound PnP (Old)",
    .internal_name = "guspnp",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = IW_GUS_PNP_OLD,
    .init          = gus_pnp_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = gus_pnp_available,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_pnp_config,
    .short_name    = "GUS PnP",
    .ide_boards    = ide_boards_quaternary
};

const device_t gus_pnp_new_device = {
    .name          = "Gravis UltraSound PnP (New)",
    .internal_name = "guspnp_new",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = IW_GUS_PNP_NEW,
    .init          = gus_pnp_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = gus_pnp_new_available,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_pnp_config,
    .short_name    = "GUS PnP",
    .ide_boards    = ide_boards_quaternary
};

const device_t gus_pnp_nocd_device = {
    .name          = "Gravis UltraSound PnP (No CD)",
    .internal_name = "guspnp_nocd",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = IW_GUS_PNP_NOCD,
    .init          = gus_pnp_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = gus_pnp_nocd_available,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_pnp_config
};

const device_t gus_pnp_compaq_device = {
    .name          = "Compaq UltraSound 32",
    .internal_name = "guspnp_compaq",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = IW_GUS_COMPAQ,
    .init          = gus_pnp_init,
    .close         = gus_close,
    .reset         = gus_reset,
    .available     = gus_pnp_compaq_available,
    .speed_changed = gus_speed_changed,
    .force_redraw  = NULL,
    .config        = gus_pnp_compaq_config,
    .alias         = "STB UltraSound 32"
};
