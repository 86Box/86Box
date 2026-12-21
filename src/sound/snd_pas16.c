/*
 * 86Box     A hypervisor and IBM PC system emulator that specializes in
 *           running old operating systems and software designed for IBM
 *           PC systems and compatibles from 1981 through fairly recent
 *           system designs based on the PCI bus.
 *
 *           This file is part of the 86Box distribution.
 *
 *           Pro Audio Spectrum, Plus and 16 emulation.
 *
 *           Original PAS uses:
 *               - 2 x OPL2;
 *               - PIT - sample rate/count;
 *               - LMC835N/LMC1982 - mixer;
 *               - YM3802 - MIDI Control System.
 *
 *           9A01 - I/O base:
 *               - base >> 2.
 *
 *           All below + I/O base.
 *
 *           B89 - Interrupt status / clear:
 *               - Bit 2 - sample rate;
 *               - Bit 3 - PCM;
 *               - Bit 4 - MIDI.
 *
 *           B88 - Audio mixer control register.
 *
 *           B8A - Audio filter control:
 *               - Bit 5 - mute?.
 *
 *           B8B - Interrupt mask / board ID:
 *               - Bits 5-7 - board ID (read only on PAS16).
 *
 *           F88 - PCM data (low).
 *
 *           F89 - PCM data (high).
 *
 *           F8A - PCM control?:
 *               - Bit 4 - input/output select (1 = output);
 *               - Bit 5 - mono/stereo select;
 *               - Bit 6 - PCM enable.
 *
 *           1388-138B - PIT clocked at 1193180 Hz:
 *               - 1388 - Sample rate;
 *               - 1389 - Sample count.
 *
 *           178B - ????.
 *           2789 - Board revision.
 *
 *           8389:
 *               - Bit 2 - 8/16 bit.
 *
 *           BF88 - Wait states.
 *
 *           EF8B:
 *               - Bit 3 - 16 bits okay ?.
 *
 *           F388:
 *               - Bit 6 - joystick enable.
 *
 *           F389:
 *               - Bits 0-2 - DMA.
 *
 *           F38A:
 *               - Bits 0-3 - IRQ.
 *
 *           F788:
 *               - Bit 1 - SB emulation;
 *               - Bit 0 - MPU401 emulation.
 *
 *           F789 - SB base address:
 *               - Bits 0-3 - Address bits 4-7.
 *
 *           FB8A - SB IRQ/DMA:
 *               - Bits 3-5 - IRQ;
 *               - Bits 6-7 - DMA.
 *
 *           FF88 - board model:
 *               - 3 = PAS16.
 *
 * Authors:  Sarah Walker, <https://pcem-emulator.co.uk/>
 *           Miran Grca, <mgrca8@gmail.com>
 *           TheCollector1995, <mariogplayer@gmail.com>
 *           Jasmine Iwanek, <jriwanek@gmail.com>
 *           win2kgamer
 *
 *           Copyright 2008-2024 Sarah Walker.
 *           Copyright 2024 Miran Grca.
 *           Copyright 2024-2026 Jasmine Iwanek.
 *           Copyright 2026 win2kgamer.
 */
#define _USE_MATH_DEFINES
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H

#include "cpu.h"
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/dma.h>
#include <86box/filters.h>
#include <86box/plat_unused.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/midi.h>
#include <86box/gameport.h>
#include <86box/pic.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/pit_fast.h>
#include <86box/rom.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_ncr5380.h>
#include <86box/snd_mpu401.h>
#include <86box/sound.h>
#include <86box/snd_opl.h>
#include <86box/snd_sb.h>
#include <86box/snd_sb_dsp.h>

#define PAS16_REC_SAFEFTY_MARGIN 4096
#define PAS16_REC_MAX_MARGIN (PAS16_REC_SAFEFTY_MARGIN * 2)

#define PAS16_FILTER_STAGES      2

typedef struct nsc_mixer_t {
    double master_l;
    double master_r;

    int bass;
    int treble;

    double fm_l;
    double fm_r;
    double imixer_l;
    double imixer_r;
    double line_l;
    double line_r;
    double cd_l;
    double cd_r;
    double mic_l;
    double mic_r;
    double pcm_l;
    double pcm_r;
    double speaker_l;
    double speaker_r;

    uint8_t lmc1982_regs[8];
    uint8_t lmc835_regs[32];

    uint8_t  im_state;
    uint16_t im_data[4];
} nsc_mixer_t;

typedef struct mv508_mixer_t {
    double master_l;
    double master_r;

    int bass;
    int treble;

    double fm_l;
    double fm_r;
    double imixer_l;
    double imixer_r;
    double line_l;
    double line_r;
    double cd_l;
    double cd_r;
    double mic_l;
    double mic_r;
    double pcm_l;
    double pcm_r;
    double speaker_l;
    double speaker_r;
    double sb_l;
    double sb_r;

    uint8_t index;
    uint8_t regs[3][128];
} mv508_mixer_t;

typedef struct pas_scsi_t {
    ncr_t ncr;

    uint8_t status;
    uint8_t buffer[512];

    int block_loaded;
    int pos;
    int host_pos;

    pc_timer_t drq_timer;
} pas_scsi_t;

typedef struct pas16_t {
    uint8_t  this_id;
    uint8_t  board_id;
    uint8_t  master_ff;
    uint8_t  has_scsi;
    uint8_t  dma;
    uint8_t  sb_irqdma;
    uint8_t  type;
    uint8_t  filter;

    uint8_t  audiofilt;
    uint8_t  audio_mixer;
    uint8_t  compat;
    uint8_t  compat_base;
    uint8_t  io_conf_1;
    uint8_t  io_conf_2;
    uint8_t  io_conf_3;
    uint8_t  io_conf_4;

    uint8_t  irq_stat;
    uint8_t  irq_ena;
    uint8_t  pcm_ctrl;
    uint8_t  prescale_div;
    uint8_t  stereo_lr;
    uint8_t  dma8_ff;
    uint8_t  waitstates;
    uint8_t  enhancedscsi;

    uint8_t  sys_conf_1;
    uint8_t  sys_conf_2;
    uint8_t  sys_conf_3;
    uint8_t  sys_conf_4;
    uint8_t  midi_ctrl;
    midi_tx_t midi_tx;
    uint8_t  midi_stat;
    uint8_t  midi_data;
    uint8_t  fifo_stat;

    uint8_t  timeout_count;
    uint8_t  timeout_status;
    uint8_t  pad_array[6];

    uint8_t  midi_queue[256];

    uint16_t base;
    uint16_t new_base;
    uint16_t sb_compat_base;
    uint16_t mpu401_base;
    uint16_t dma8_dat;
    uint16_t ticks;
    uint16_t pcm_dat_l;
    uint16_t pcm_dat_r;
    uint16_t pcm_next_l;

    int32_t  pcm_buffer[2][(SOUNDBUFLEN + SOUND_BLOCK_SLACK) * 2];

    int      pos;
    int      midi_r;
    int      midi_w;
    int      midi_uart_out;
    int      midi_uart_in;
    int      midi_used;
    int      sysex;

    int      irq;
    int      scsi_irq;

    uint8_t  is_old_pas;
    uint8_t  ym3802_ivr;
    uint8_t  ym3802_rgr;
    uint8_t  ym3802_isr;
    uint8_t  ym3802_icr;
    uint8_t  ym3802_banked_idx;
    uint8_t  ym3802_reg4_banked[16];
    uint8_t  ym3802_reg5_banked[16];
    uint8_t  ym3802_reg6_banked[16];
    uint8_t  ym3802_reg7_banked[16];

    uint16_t ym3802_gen_timer;
    pc_timer_t ym3802_gentimer;

    nsc_mixer_t   nsc_mixer;
    mv508_mixer_t mv508_mixer;

    fm_drv_t opl;
    fm_drv_t opl2;
    sb_dsp_t dsp;

    void       *src_snd;
    void       *src_sb;
    void       *src_music;
    void       *line_mon; /* the mixer playing the line in */
    const int  *clock;

    mpu_t *  mpu;

    void *gameport;

    pitf_t * pit;

    pas_scsi_t scsi;

    pc_timer_t scsi_timer;

    /* Recording */
    uint8_t rate_div;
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

    /* Output filter */
    double filter_cutoff;
    int    filter_rate;
    double filter_b[PAS16_FILTER_STAGES][3];
    double filter_a[PAS16_FILTER_STAGES][2];
    double filter_x[2][PAS16_FILTER_STAGES][2];
    double filter_y[2][PAS16_FILTER_STAGES][2];
} pas16_t;

static uint8_t pas16_next = 0;

static void    pas16_update(pas16_t *pas16);

static int pas16_dmas[8]    = { 4, 1, 2, 3, 0, 5, 6, 7 };
static int pas16_sb_irqs[8] = { 0, 2, 3, 5, 7, 10, 11, 12 };
static int pas16_sb_dmas[8] = { 0, 1, 2, 3 };
static int pas16_scsi_irqs[16] = { -1, 9, 3, 4, 5, 6, 7, 10, 11, 12, -1, -1, 15, -1, -1, -1};

enum {
    PAS16_INT_SAMP = 0x04,
    PAS16_INT_PCM  = 0x08,
    PAS16_INT_MIDI = 0x10
};

enum {
    PAS16_PCM_MONO = 0x20,
    PAS16_PCM_ENA  = 0x40,
    PAS16_PCM_DMA_ENA = 0x80
};

enum {
    PAS16_SC2_16BIT  = 0x04,
    PAS16_SC2_MSBINV = 0x10
};

enum {
    PAS16_FILT_MUTE = 0x20
};

enum {
    STATE_SM_IDLE = 0x00,
    STATE_LMC1982_ADDR   = 0x10,
    STATE_LMC1982_ADDR_0 = 0x10,
    STATE_LMC1982_ADDR_1,
    STATE_LMC1982_ADDR_2,
    STATE_LMC1982_ADDR_3,
    STATE_LMC1982_ADDR_4,
    STATE_LMC1982_ADDR_5,
    STATE_LMC1982_ADDR_6,
    STATE_LMC1982_ADDR_7,
    STATE_LMC1982_ADDR_OVER,
    STATE_LMC1982_DATA   = 0x10,
    STATE_LMC1982_DATA_0 = 0x20,
    STATE_LMC1982_DATA_1,
    STATE_LMC1982_DATA_2,
    STATE_LMC1982_DATA_3,
    STATE_LMC1982_DATA_4,
    STATE_LMC1982_DATA_5,
    STATE_LMC1982_DATA_6,
    STATE_LMC1982_DATA_7,
    STATE_LMC1982_DATA_8,
    STATE_LMC1982_DATA_9,
    STATE_LMC1982_DATA_A,
    STATE_LMC1982_DATA_B,
    STATE_LMC1982_DATA_C,
    STATE_LMC1982_DATA_D,
    STATE_LMC1982_DATA_E,
    STATE_LMC1982_DATA_F,
    STATE_LMC1982_DATA_OVER,
    STATE_LMC835_DATA   = 0x40,
    STATE_LMC835_DATA_0 = 0x40,
    STATE_LMC835_DATA_1,
    STATE_LMC835_DATA_2,
    STATE_LMC835_DATA_3,
    STATE_LMC835_DATA_4,
    STATE_LMC835_DATA_5,
    STATE_LMC835_DATA_6,
    STATE_LMC835_DATA_7,
    STATE_LMC835_DATA_OVER,
};

#define    STATE_DATA_MASK           0x07
#define    STATE_DATA_MASK_W         0x0f

#define    LMC1982_ADDR              0x00
#define    LMC1982_DATA              0x01
#define    LMC835_ADDR               0x02
#define    LMC835_DATA               0x03

#define    LMC835_FLAG_ADDR          0x80

#define    SERIAL_MIXER_IDENT        0x10
#define    SERIAL_MIXER_STROBE       0x04
#define    SERIAL_MIXER_CLOCK        0x02
#define    SERIAL_MIXER_DATA         0x01
#define    SERIAL_MIXER_RESET_PCM    0x01

#define PAS16_PCM_AND_DMA_ENA (PAS16_PCM_ENA | PAS16_PCM_DMA_ENA)

/*
   LMC1982CIN registers (data bits 7 and 6 are always don't care):
   - 40              = Mode (0x01 = INPUT2);
   - 41              = 0 = Loudness (1 = on, 0 = off), 1 = Stereo Enhance (1 = on, 0 = off)
                       (0x00);
   - 42              = Bass, 00-0c (0x06);
   - 43              = Treble, 00-0c (0x06);
   - 45 [L] / 44 [R] = Master, 28-00, counting down (0x28, later 0xa8);
   - 46              = ???? (0x05 = Stereo).
 */
#define LMC1982_REG_MASK      0xf8    /* LMC1982CIN: Register Mask */
#define LMC1982_REG_VALID     0x40    /* LMC1982CIN: Register Valid Value */

#define LMC1982_REG_ISELECT   0x00    /* LMC1982CIN: Input Select + Mute */
#define LMC1982_REG_LES       0x01    /* LMC1982CIN: Loudness, Enhanced Stereo */
#define LMC1982_REG_BASS      0x02    /* LMC1982CIN: Bass */
#define LMC1982_REG_TREBLE    0x03    /* LMC1982CIN: Treble */
/* The Windows 95 driver indicates left and right are swapped in the wiring. */
#define LMC1982_REG_VOL_L     0x04    /* LMC1982CIN: Left Volume */
#define LMC1982_REG_VOL_R     0x05    /* LMC1982CIN: Right Volume */
#define LMC1982_REG_MODE      0x06    /* LMC1982CIN: Mode */
#define LMC1982_REG_DINPUT    0x07    /* LMC1982CIN: Digital Input 1 and 2 */

/* Bits 7-2: Don't care. */
#define LMC1982_ISELECT_MASK  0x03    /* LMC1982CIN: Input Select: Mask */
#define LMC1982_ISELECT_I1    0x00    /* LMC1982CIN: Input Select: INPUT1 */
#define LMC1982_ISELECT_I2    0x01    /* LMC1982CIN: Input Select: INPUT2 */
#define LMC1982_ISELECT_NA    0x02    /* LMC1982CIN: Input Select: N/A */
#define LMC1982_ISELECT_MUTE  0x03    /* LMC1982CIN: Input Select: MUTE */

/* Bits 7-2: Don't care. */
#define LMC1982_LES_MASK      0x03    /* LMC1982CIN: Loudness, Enhanced Stereo: Mask */
#define LMC1982_LES_BOTH_OFF  0x00    /* LMC1982CIN: Loudness OFF, Enhanced Stereo OFF */
#define LMC1982_L_ON_ES_OFF   0x01    /* LMC1982CIN: Loudness ON, Enhanced Stereo OFF */
#define LMC1982_L_OFF_ES_ON   0x02    /* LMC1982CIN: Loudness OFF, Enhanced Stereo ON */
#define LMC1982_LES_BOTH_ON   0x03    /* LMC1982CIN: Loudness OFF, Enhanced Stereo ON */

/* Bits 7-3: Don't care. */
#define LMC1982_MODE_MASK     0x07    /* LMC1982CIN: Mode: Mask */
#define LMC1982_MODE_MONO_L   0x04    /* LMC1982CIN: Mode: Left Mono */
#define LMC1982_MODE_STEREO   0x05    /* LMC1982CIN: Mode: Stereo */
#define LMC1982_MODE_MONO_R   0x06    /* LMC1982CIN: Mode: Right Mono */
#define LMC1982_MODE_MONO_R_2 0x07    /* LMC1982CIN: Mode: Right Mono (Alternate value) */

/* Bits 7-2: Don't care. */
#define LMC1982_DINPUT_MASK   0x03    /* LMC1982CIN: Digital Input 1 and 2: Mask */
#define LMC1982_DINPUT_DI1    0x01    /* LMC1982CIN: Digital Input 1 */
#define LMC1982_DINPUT_DI2    0x02    /* LMC1982CIN: Digital Input 2 */

/*
   LMC835N registers:
   - 01 [L] / 08 [R] = FM, 00-2f, bit 6 = clear, but the DOS driver sets
                       the bit, indicating a volume boost (0x69);
   - 02 [L] / 09 [R] = Rec. monitor, 00-2f, bit 6 = clear (0x29);
   - 03 [L] / 0A [R] = Line in, 00-2f, bit 6 = clear, except for the DOS
                       driver (0x69);
   - 04 [L] / 0B [R] = CD, 00-2f, bit 6 = clear, except for the DOS driver
                       (0x69);
   - 05 [L] / 0C [R] = Microphone, 00-2f, bit 6 = clear, except for the DOS
                       driver (0x44);
   - 06 [L] / 0D [R] = Wave out, 00-2f, bit 6 = set, except for DOS driver,
                       which clears the bit (0x29);
   - 07 [L] / 0E [R] = PC speaker, 00-2f, bit 6 = clear, except for the DOS
                       drive (0x06).
   The registers for which the DOS driver sets the boost, also have bit 6
   set in the address, despite the fact it should be a don't care - why?
   Apparently, no Sound Blaster control.
*/
#define LMC835_REG_MODE       0x00    /* LMC835N: Mode, not an actual register, but our internal register
                                                  to store the mode for Channels A (1-7) and B (8-e). */

#define LMC835_REG_FM_L       0x01    /* LMC835N: FM Left */
#define LMC835_REG_IMIXER_L   0x02    /* LMC835N: Record Monitor Left */
#define LMC835_REG_LINE_L     0x03    /* LMC835N: Line in Left */
#define LMC835_REG_CDROM_L    0x04    /* LMC835N: CD Left */
#define LMC835_REG_MIC_L      0x05    /* LMC835N: Microphone Left */
#define LMC835_REG_PCM_L      0x06    /* LMC835N: Wave out Left */
#define LMC835_REG_SPEAKER_L  0x07    /* LMC83N5: PC speaker Left */

#define LMC835_REG_FM_R       0x08    /* LMC835N: FM Right */
#define LMC835_REG_IMIXER_R   0x09    /* LMC835N: Record Monitor Right */
#define LMC835_REG_LINE_R     0x0a    /* LMC835N: Line in Right */
#define LMC835_REG_CDROM_R    0x0b    /* LMC835N: CD Right */
#define LMC835_REG_MIC_R      0x0c    /* LMC835N: Microphone Right */
#define LMC835_REG_PCM_R      0x0d    /* LMC835N: Wave out Right */
#define LMC835_REG_SPEAKER_R  0x0e    /* LMC83N5: PC speaker Right */

#define MV508_ADDRESS    0x80    /* Flag indicating it is the address */
/*
   I think this may actually operate as such:
       - Bit 6: Mask left channel;
       - Bit 5: Mask right channel.
 */
#define MV508_CHANNEL    0x60
#define MV508_LEFT       0x20
#define MV508_RIGHT      0x40
#define MV508_BOTH       0x00
#define MV508_MIXER      0x10    /* Flag indicating it is a mixer rather than a volume */

#define MV508_INPUT_MIX  0x20    /* Flag indicating the selected mixer is input */

#define MV508_MASTER_A   0x01    /* Volume: Output */
#define MV508_MASTER_B   0x02    /* Volume: DSP input */
#define MV508_BASS       0x03    /* Volume: Bass */
#define MV508_TREBLE     0x04    /* Volume: Treble */
#define MV508_MODE       0x05    /* Volume: Mode */

#define MV508_LOUDNESS   0x04    /* Mode: Loudness */
#define MV508_ENH_MASK   0x03    /* Mode: Stereo enhancement bit mask */
#define MV508_ENH_NONE   0x00    /* Mode: No stereo enhancement */
#define MV508_ENH_40     0x01    /* Mode: 40% stereo enhancement */
#define MV508_ENH_60     0x02    /* Mode: 60% stereo enhancement */
#define MV508_ENH_80     0x03    /* Mode: 80% stereo enhancement */

#define MV508_FM         0x00    /* Mixer: FM */
#define MV508_IMIXER     0x01    /* Mixer: Input mixer (recording monitor) */
#define MV508_LINE       0x02    /* Mixer: Line in */
#define MV508_CDROM      0x03    /* Mixer: CD-ROM */
#define MV508_MIC        0x04    /* Mixer: Microphone */
#define MV508_PCM        0x05    /* Mixer: PCM */
#define MV508_SPEAKER    0x06    /* Mixer: PC Speaker */
#define MV508_SB         0x07    /* Mixer: Sound Blaster DSP */

#define MV508_REG_MASTER_A_L    (MV508_MASTER_A | MV508_LEFT)
#define MV508_REG_MASTER_A_R    (MV508_MASTER_A | MV508_RIGHT)
#define MV508_REG_MASTER_B_L    (MV508_MASTER_B | MV508_LEFT)
#define MV508_REG_MASTER_B_R    (MV508_MASTER_B | MV508_RIGHT)
#define MV508_REG_BASS          (MV508_BASS | MV508_LEFT)
#define MV508_REG_TREBLE        (MV508_TREBLE | MV508_LEFT)

#define MV508_REG_FM_L          (MV508_MIXER | MV508_FM | MV508_LEFT)
#define MV508_REG_FM_R          (MV508_MIXER | MV508_FM | MV508_RIGHT)
#define MV508_REG_IMIXER_L      (MV508_MIXER | MV508_IMIXER | MV508_LEFT)
#define MV508_REG_IMIXER_R      (MV508_MIXER | MV508_IMIXER | MV508_RIGHT)
#define MV508_REG_LINE_L        (MV508_MIXER | MV508_LINE | MV508_LEFT)
#define MV508_REG_LINE_R        (MV508_MIXER | MV508_LINE | MV508_RIGHT)
#define MV508_REG_CDROM_L       (MV508_MIXER | MV508_CDROM | MV508_LEFT)
#define MV508_REG_CDROM_R       (MV508_MIXER | MV508_CDROM | MV508_RIGHT)
#define MV508_REG_MIC_L         (MV508_MIXER | MV508_MIC | MV508_LEFT)
#define MV508_REG_MIC_R         (MV508_MIXER | MV508_MIC | MV508_RIGHT)
#define MV508_REG_PCM_L         (MV508_MIXER | MV508_PCM | MV508_LEFT)
#define MV508_REG_PCM_R         (MV508_MIXER | MV508_PCM | MV508_RIGHT)
#define MV508_REG_SPEAKER_L     (MV508_MIXER | MV508_SPEAKER | MV508_LEFT)
#define MV508_REG_SPEAKER_R     (MV508_MIXER | MV508_SPEAKER | MV508_RIGHT)
#define MV508_REG_SB_L          (MV508_MIXER | MV508_SB | MV508_LEFT)
#define MV508_REG_SB_R          (MV508_MIXER | MV508_SB | MV508_RIGHT)

/*
   Also used for the MVA508.
 */
static double lmc1982_bass_treble_4bits[16];

/*
   Copied from the Sound Blaster code: -62 dB to 0 dB in 2 dB steps.
   Note that these are voltage dB's, so it corresonds in power dB
   (formula for conversion to percentage: 10 ^ (dB / 10)) to -31 dB
   to 0 dB in 1 dB steps.

   This is used for the MVA508 Volumes.
 */
static const double mva508_att_2dbstep_5bits[] = {
       25.0,    32.0,    41.0,    51.0,    65.0,    82.0,   103.0,   130.0,
      164.0,   206.0,   260.0,   327.0,   412.0,   519.0,   653.0,   822.0,
     1036.0,  1304.0,  1641.0,  2067.0,  2602.0,  3276.0,  4125.0,  5192.0,
     6537.0,  8230.0, 10362.0, 13044.0, 16422.0, 20674.0, 26027.0, 32767.0
};

/*
   The same but in 1 dB steps, used for the MVA508 Master Volume.
 */
static const double mva508_att_1dbstep_6bits[] = {
       18.0,    25.0,    29.0,    32.0,    36.0,    41.0,    46.0,    51.0,
       58.0,    65.0,    73.0,    82.0,    92.0,   103.0,   116.0,   130.0,
      146.0,   164.0,   184.0,   206.0,   231.0,   260.0,   292.0,   327.0,
      367.0,   412.0,   462.0,   519.0,   582.0,   653.0,   733.0,   822.0,
      923.0,  1036.0,  1162.0,  1304.0,  1463.0,  1641.0,  1842.0,  2067.0,
     2319.0,  2602.0,  2920.0,  3276.0,  3676.0,  4125.0,  4628.0,  5192.0,
     5826.0,  6537.0,  7335.0,  8230.0,  9234.0, 10362.0, 11626.0, 13044.0,
    14636.0, 16422.0, 18426.0, 20674.0, 23197.0, 26027.0, 29204.0, 32767.0
};

/*
   In 2 dB steps again, but to -80 dB and counting down (0 = Flat), used
   for the LMC1982CIN Master Volume.
 */
static const double lmc1982_att_2dbstep_6bits[] = {
    32767.0, 26027.0, 20674.0, 16422.0, 13044.0, 10362.0,  8230.0,  6537.0,
     5192.0,  4125.0,  3276.0,  2602.0,  2067.0,  1641.0,  1304.0,  1036.0,
      822.0,   653.0,   519.0,   412.0,   327.0,   260.0,   206.0,   164.0,
      130.0,   103.0,    82.0,    65.0,    51.0,    41.0,    32.0,    25.0,
       20.0,    16.0,    13.0,    10.0,     8.0,     6.0,     5.0,     4.0,
        3.0,     3.0,     3.0,     3.0,     3.0,     3.0,     3.0,     3.0,
        3.0,     3.0,     3.0,     3.0,     3.0,     3.0,     3.0,     3.0,
        3.0,     3.0,     3.0,     3.0,     3.0,     3.0,     3.0,     3.0
};

/*
    LMC385N attenuation, both +/- 12 dB and +/- 6 dB.

    Since the DOS and Windows 95 driver diverge on boost vs. cut for
    the various inputs, I think it is best to just do a 12 dB cut on
    the input, and then apply cut or boost as needed. I have factored
    in said cut in the below values.
 */
static const double lmc835_att_1dbstep_7bits[128] = {
    /* Flat */
    [0x40] =  8230.0,    /*       Flat  */
    /* Boost */
    [0x60] =  9234.0,    /*  1 dB Boost */
    [0x50] = 10362.0,    /*  2 dB Boost */
    [0x48] = 11626.0,    /*  3 dB Boost */
    [0x44] = 13044.0,    /*  4 dB Boost */
    [0x42] = 14636.0,    /*  5 dB Boost */
    [0x52] = 16422.0,    /*  6 dB Boost */
    [0x6a] = 18426.0,    /*  7 dB Boost */
    [0x56] = 20674.0,    /*  8 dB Boost */
    [0x41] = 23197.0,    /*  9 dB Boost */
    [0x69] = 26027.0,    /* 10 dB Boost */
    [0x6d] = 29204.0,    /* 11 dB Boost */
    /* The Win95 drivers use D5-D0 = 1D instead of 2D, datasheet erratum? */
    [0x5d] = 29204.0,    /* 11 dB Boost */
    [0x6f] = 32767.0,    /* 12 dB Boost */
    /* Flat */
    /* The datasheet says this should be Flat (1.0) but the
       Windows 95 drivers use this as basically mute (12 dB Cut). */
    [0x00] =  2067.0,    /* 12 dB Cut   */
    /* Cut - D5-D0 = 2F is minimum cut (0 dB) according to Windows 95 */
    [0x20] =  2319.0,    /* 11 dB Cut   */
    [0x10] =  2602.0,    /* 10 dB Cut   */
    [0x08] =  2920.0,    /*  9 dB Cut   */
    [0x04] =  3276.0,    /*  8 dB Cut   */
    [0x02] =  3676.0,    /*  7 dB Cut   */
    [0x12] =  4125.0,    /*  6 dB Cut   */
    [0x2a] =  4628.0,    /*  5 dB Cut   */
    [0x16] =  5192.0,    /*  4 dB Cut   */
    [0x01] =  5826.0,    /*  3 dB Cut   */
    [0x29] =  6537.0,    /*  2 dB Cut   */
    [0x2d] =  7335.0,    /*  1 dB Cut   */
    /* The Win95 drivers use D5-D0 = 1D instead of 2D, datasheet erratum? */
    [0x1d] =  7335.0,    /*  1 dB Cut   */
    [0x2f] =  8230.0,    /*       Flat  */
                 0.0
};

static const double lmc835_att_05dbstep_7bits[128] = {
    /* Flat */
    [0x40] =  8230.0,    /*        Flat  */
    /* Boost */
    [0x60] =  8718.0,    /* 0.5 dB Boost */
    [0x50] =  9234.0,    /* 1.0 dB Boost */
    [0x48] =  9782.0,    /* 1.5 dB Boost */
    [0x44] = 10362.0,    /* 2.0 dB Boost */
    [0x42] = 10975.0,    /* 2.5 dB Boost */
    [0x52] = 11626.0,    /* 3.0 dB Boost */
    [0x6a] = 12315.0,    /* 3.5 dB Boost */
    [0x56] = 13044.0,    /* 4.0 dB Boost */
    [0x41] = 13817.0,    /* 4.5 dB Boost */
    [0x69] = 14636.0,    /* 5.0 dB Boost */
    [0x6d] = 15503.0,    /* 5.5 dB Boost */
    /* The Win95 drivers use D5-D0 = 1D instead of 2D, datasheet erratum? */
    [0x5d] = 15503.0,    /* 5.5 dB Boost */
    [0x6f] = 16422.0,    /* 6.0 dB Boost */
    /* Flat */
    /* The datasheet says this should be Flat (1.0) but the
       Windows 95 drivers use this as basically mute (12 dB Cut). */
    [0x00] =  4125.0,    /* 6.0 dB Cut   */
    /* Cut - D5-D0 = 2F is minimum cut (0 dB) according to Windows 95 */
    [0x20] =  4369.0,    /* 5.5 dB Cut   */
    [0x10] =  4628.0,    /* 5.0 dB Cut   */
    [0x08] =  4920.0,    /* 4.5 dB Cut   */
    [0x04] =  5192.0,    /* 4.0 dB Cut   */
    [0x02] =  5500.0,    /* 3.5 dB Cut   */
    [0x12] =  5826.0,    /* 3.0 dB Cut   */
    [0x2a] =  6172.0,    /* 2.5 dB Cut   */
    [0x16] =  6537.0,    /* 2.0 dB Cut   */
    [0x01] =  6925.0,    /* 1.5 dB Cut   */
    [0x29] =  7335.0,    /* 1.0 dB Cut   */
    [0x2d] =  7770.0,    /* 0.5 dB Cut   */
    /* The Win95 drivers use D5-D0 = 1D instead of 2D, datasheet erratum? */
    [0x1d] =  7770.0,    /* 0.5 dB Cut   */
    [0x2f] =  8230.0,    /*        Flat  */
                 0.0
};

/* The output filter (audio filter register bits 0-4) is a 4th order
   Butterworth lowpass made of two biquads, run at the source rate. Its delay
   is set by the cutoff frequency, not by a number of samples, so the sound
   doesn't move in time when the sample rate changes. */
static void
pas16_filter_design(pas16_t *pas16, const int rate)
{
    static const double q[PAS16_FILTER_STAGES] = { 0.54119610014619698, 1.30656296487637653 };
    double              fc                     = pas16->filter_cutoff;
    double              w0;
    double              cw;
    double              sw;

    /* Same limit as filter_get_coefs(). */
    if (fc > (0.45 * rate))
        fc = 0.45 * rate;

    w0 = (2.0 * M_PI * fc) / ((double) rate);
    cw = cos(w0);
    sw = sin(w0);

    for (int s = 0; s < PAS16_FILTER_STAGES; s++) {
        const double alpha = sw / (2.0 * q[s]);
        const double a0    = 1.0 + alpha;

        pas16->filter_b[s][0] = ((1.0 - cw) / 2.0) / a0;
        pas16->filter_b[s][1] = (1.0 - cw) / a0;
        pas16->filter_b[s][2] = pas16->filter_b[s][0];
        pas16->filter_a[s][0] = (-2.0 * cw) / a0;
        pas16->filter_a[s][1] = (1.0 - alpha) / a0;
    }

    pas16->filter_rate = rate;
}

static void
pas16_set_filter_cutoff(pas16_t *pas16, const double cutoff)
{
    if (cutoff != pas16->filter_cutoff) {
        pas16->filter_cutoff = cutoff;
        /* Redesigned by pas16_check_filter_rate() before the next buffer. */
        pas16->filter_rate = 0;
    }
}

static double
pas16_filter(pas16_t *pas16, const int ch, double in)
{
    for (int s = 0; s < PAS16_FILTER_STAGES; s++) {
        const double *b   = pas16->filter_b[s];
        const double *a   = pas16->filter_a[s];
        double       *x   = pas16->filter_x[ch][s];
        double       *y   = pas16->filter_y[ch][s];
        const double  out = filter_flush((b[0] * in) + (b[1] * x[0]) + (b[2] * x[1]) - (a[0] * y[0]) - (a[1] * y[1]));

        x[1] = x[0];
        x[0] = in;
        y[1] = y[0];
        y[0] = out;
        in   = out;
    }

    return in;
}

/* The host rate of the source follows the PCM sample rate, so the analog
   filter cutoff has to be re-derived whenever the host rate changes. */
static void
pas16_check_filter_rate(pas16_t *pas16)
{
    const int rate = sound_source_get_rate(pas16->src_snd);

    filters_set_rate(0, (double) rate);
    filters_set_rate(3, (double) rate);

    if (pas16->filter && (rate > 0) && (rate != pas16->filter_rate))
        pas16_filter_design(pas16, rate);
}

static void
pas16_request_rate(pas16_t *pas16, const uint8_t stereo_alt)
{
    const ctrf_t *ctr   = &pas16->pit->counters[0];
    const uint64_t reload = (ctr->l == 0) ? 0x10000ULL : (uint64_t) ctr->l;

    if (ctr->pit_const != 0) {
        double rate = (1000000.0 * (double) TIMER_USEC) / ((double) reload * (double) ctr->pit_const);

        if (stereo_alt)
            rate /= 2.0;
        sound_source_set_rate(pas16->src_snd, rate);
    }
}

#ifdef ENABLE_PAS16_LOG
int pas16_do_log = ENABLE_PAS16_LOG;

static void
pas16_log(const char *fmt, ...)
{
    va_list ap;

    if (pas16_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pas16_log(fmt, ...)
#endif

static uint8_t
pas16_in(uint16_t port, void *priv);
static void
pas16_out(uint16_t port, uint8_t val, void *priv);
static uint8_t
pas_in(uint16_t port, void *priv);
static void
pas_out(uint16_t port, uint8_t val, void *priv);

static int
pas_scsi_irq_enable(void *priv, UNUSED(void *ext_priv), int state)
{
    ncr_t *ncr = (ncr_t *) priv;

    if (ncr->irq_state != state) {
        ncr->irq_state = state;

        pas16_log("NCR IRQ=%d, state=%02x.\n", ncr->irq, state);
        ncr5380_irq(ncr, state);
    }
    return 1;
}

static int
pas16_scsi_irq_enable(void *priv, void *ext_priv, int state)
{
    pas16_t *pas16 = (pas16_t *) ext_priv;
    ncr_t *ncr = (ncr_t *) priv;

    if (ncr->irq_state != state) {
        ncr->irq_state = state;

        if (pas16->sys_conf_4 & 0x20) {
            pas16_log("NCR IRQ=%d, state=%02x.\n", ncr->irq, state);
            ncr5380_irq(ncr, state);
        }
    }
    return 1;
}

static void
pas_scsi_dma_mode_ext(void *priv, void *ext_priv, uint8_t val)
{
    pas16_t     *pas16  = (pas16_t *) ext_priv;
    ncr_t       *ncr    = (ncr_t *) priv;
    scsi_bus_t  *scsi_bus = &ncr->scsibus;

    if ((val & MODE_DMA) && !(ncr->old_mode & MODE_DMA))
        ncr->irq_ena(ncr, ncr->priv, 1);
    else if (!(val & MODE_DMA) && (ncr->old_mode & MODE_DMA))
        ncr->irq_ena(ncr, ncr->priv, 0);

    /*When a pseudo-DMA transfer has completed (Send or Initiator Receive), mark it as complete and idle the status*/
    if (!pas16->scsi.block_loaded) {
        if (!(val & MODE_DMA)) {
            ncr->tcr &= ~TCR_LAST_BYTE_SENT;
            ncr->isr &= ~STATUS_END_OF_DMA;
            scsi_bus->tx_mode = PIO_TX_BUS;
            pas16_log("%04X:%08X: End of DMA, ID=%d.\n", CS, cpu_state.pc, scsi_bus->target_id);
        }
    }
}

static int
pas_scsi_dma_send_ext(void *priv, void *ext_priv)
{
    pas16_t         *pas16  = (pas16_t *) ext_priv;
    ncr_t           *ncr    = (ncr_t *) priv;
    scsi_bus_t      *scsi_bus = &ncr->scsibus;
    scsi_device_t   *dev    = &scsi_devices[ncr->bus][scsi_bus->target_id];

    if ((ncr->mode & MODE_DMA) && (dev->buffer_length > 0)) {
        memset(pas16->scsi.buffer, 0, MIN(512, dev->buffer_length));
        pas16->scsi.host_pos = 0;

        pas16->scsi.block_loaded = 1;
        pas16->scsi.status |= 0x04;
    }
    return 1;
}

static int
pas_scsi_dma_initiator_receive_ext(void *priv, void *ext_priv)
{
    pas16_t         *pas16  = (pas16_t *) ext_priv;
    ncr_t           *ncr    = (ncr_t *) priv;
    scsi_bus_t      *scsi_bus = &ncr->scsibus;
    scsi_device_t   *dev    = &scsi_devices[ncr->bus][scsi_bus->target_id];

    if ((ncr->mode & MODE_DMA) && (dev->buffer_length > 0)) {
        memset(pas16->scsi.buffer, 0, MIN(512, dev->buffer_length));
        pas16->scsi.host_pos = MIN(512, dev->buffer_length);

        pas16->scsi.block_loaded = 1;
        pas16->scsi.status &= ~0x04;
        timer_on_auto(&pas16->scsi.drq_timer, 10.0);
    }
    return 1;
}

static void
pas_scsi_timer_on_auto(void *ext_priv, double period)
{
    pas16_t *pas16 = (pas16_t *) ext_priv;

    if (period <= 0.0)
        timer_stop(&pas16->scsi.drq_timer);
    else if ((period > 0.0) && !timer_is_enabled(&pas16->scsi.drq_timer))
        timer_on_auto(&pas16->scsi.drq_timer, period);
}

static void
pas16_update_irq(pas16_t *pas16)
{
    if (pas16->midi_stat & pas16->midi_ctrl & 0x1c) {
        pas16->irq_stat |= PAS16_INT_MIDI;
        if ((pas16->irq != -1) && (pas16->irq_ena & PAS16_INT_MIDI))
            picint(1 << pas16->irq);
    } else if (pas16->irq_stat & PAS16_INT_MIDI) {
        pas16->irq_stat &= ~PAS16_INT_MIDI;
        if ((pas16->irq != -1) && !(pas16->irq_stat & 0x0f))
            picintc(1 << pas16->irq);
    }
}

static void
pas_update_irq(pas16_t *pas16)
{
    if ((pas16->ym3802_reg5_banked[0x03] & 0x01) && (pas16->ym3802_reg4_banked[0x03] & 0x80)) {
        pas16->irq_stat |= PAS16_INT_MIDI;
        pas16->ym3802_ivr |= 0x0a;
        pas16->ym3802_isr |= 0x20;
        if ((pas16->irq != -1) && (pas16->irq_ena & PAS16_INT_MIDI))
            picint(1 << pas16->irq);
    }
}

static void
pas16_tx_complete(void *priv)
{
    pas16_t *pas16 = priv;

    /* MIDI status 1B88h, D4 half-empty and D3 empty. */
    if (pas16->midi_tx.count == 8)
        pas16->midi_stat |= 0x10;
    if (!pas16->midi_tx.count)
        pas16->midi_stat |= 0x08;
    pas16_update_irq(pas16);
}

static void
pas_clear_irq(pas16_t *pas16, uint8_t mask)
{
    pas16->ym3802_isr &= ~mask;
    pas16->ym3802_ivr = pas16->ym3802_reg4_banked[0] & 0xe0;
    if (pas16->ym3802_isr & 0x80)
        pas16->ym3802_ivr |= 0x0e;
    else if (pas16->ym3802_isr & 0x40)
        pas16->ym3802_ivr |= 0x0c;
    else if (pas16->ym3802_isr & 0x20)
        pas16->ym3802_ivr |= 0x0a;
    if (!pas16->ym3802_isr) {
        pas16->irq_stat &= ~PAS16_INT_MIDI;
        if ((pas16->irq != -1) && !(pas16->irq_stat & 0x0f))
            picintc(1 << pas16->irq);
    }
}

/* YM3802 IRQ 6 is raised when the last FIFO byte enters the shifter. */
static void
pas_tx_update(void *priv)
{
    pas16_t *pas16 = priv;

    if ((pas16->midi_tx.count > 1) && (pas16->ym3802_isr & 0x40))
        pas_clear_irq(pas16, 0x40);
    else if ((pas16->midi_tx.count == 1) && (pas16->ym3802_reg6_banked[0] & 0x40)) {
        pas16->ym3802_isr |= 0x40;
        if (!(pas16->ym3802_isr & 0x80))
            pas16->ym3802_ivr = (pas16->ym3802_reg4_banked[0] & 0xe0) | 0x0c;
        pas16->irq_stat |= PAS16_INT_MIDI;
        if ((pas16->irq != -1) && (pas16->irq_ena & PAS16_INT_MIDI))
            picint(1 << pas16->irq);
    }
}

void
ym3802_gentimer_poll(void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;

    timer_set_delay_u64(&pas16->ym3802_gentimer, (pas16->ym3802_gen_timer * 8 * TIMER_USEC));

    if (pas16->ym3802_reg6_banked[0x00] & 0x80) {
        pas16->irq_stat |= PAS16_INT_MIDI;
        pas16->ym3802_ivr |= 0x0e;
        pas16->ym3802_isr |= 0x80;
        if ((pas16->irq != -1) && (pas16->irq_ena & PAS16_INT_MIDI))
            picint(1 << pas16->irq);
    }
}

static uint8_t
pas_in(uint16_t port, void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;
    ncr_t *ncr = &pas16->scsi.ncr;
    scsi_bus_t *scsi_bus = &ncr->scsibus;
    scsi_device_t *dev = NULL;
    uint8_t ret = 0xff;

    port -= 0x388;

    switch (port) {
        case 0x0000 ... 0x0001:
            ret = pas16->opl.read(port + 0x388, pas16->opl.priv);
            break;
        case 0x0002 ... 0x0003:
            ret = pas16->opl2.read(port + 0x38A, pas16->opl2.priv);
            break;
        case 0x0400 ... 0x0401: /* Alias for reading first OPL? */
            ret = pas16->opl.read(port + 0x388, pas16->opl.priv);
            break;

        case 0x0801:
            ret = pas16->irq_stat & 0xdf;
            break;
        case 0x0802:
            ret = pas16->audiofilt;
            break;
        case 0x0803:
            ret = pas16->irq_ena;
            pas16_log("IRQ Mask read=%02X\n", ret);
            break;

        case 0x0c02:
            ret = pas16->pcm_ctrl;
            break;

        case 0x1400:
            ret = pas16->ym3802_ivr;
            if (pas16->ym3802_isr == 0x00)
                ret |= 0x10;
            pas16_log("YM3802 IVR read: ivr = %02X, isr = %02X\n", pas16->ym3802_ivr, pas16->ym3802_isr);
            break;
        case 0x1401:
            ret = pas16->ym3802_rgr;
            break;
        case 0x1402:
            ret = pas16->ym3802_isr;
            break;

        case 0x1800:
            ret = pas16->ym3802_reg4_banked[pas16->ym3802_banked_idx];
            if (pas16->ym3802_banked_idx == 0x05)
                ret = ((pas16->midi_tx.count <= 1) ? 0x80 : 0) |
                      (midi_tx_ready(&pas16->midi_tx) ? 0x40 : 0) |
                      (pas16->midi_tx.count ? 0x01 : 0);
            break;
        case 0x1801:
            ret = pas16->ym3802_reg5_banked[pas16->ym3802_banked_idx];
            break;
        case 0x1802:
            ret = pas16->ym3802_reg6_banked[pas16->ym3802_banked_idx];
            if (pas16->ym3802_banked_idx == 0x03) {
                ret = 0;
                if (pas16->ym3802_reg5_banked[0x03] & 0x01) {
                    ret = pas16->midi_queue[pas16->midi_r];
                    pas16_log("Read MIDI queue %02X\n", pas16->midi_queue[pas16->midi_r]);
                    if (pas16->midi_r != pas16->midi_w) {
                        pas16->midi_r++;
                        pas16->midi_r &= 0xff;
                        if (pas16->midi_used > 0)
                            pas16->midi_used--;
                    }
                    if (pas16->midi_r == pas16->midi_w) {
                        pas16->ym3802_reg4_banked[0x03] &= 0x7f;
                        pas16->ym3802_isr &= 0xdf;
                    }
                }
                pas_update_irq(pas16);
            }
            break;
        case 0x1803:
            ret = pas16->ym3802_reg7_banked[pas16->ym3802_banked_idx];
            break;

        case 0x1c00 ... 0x1c03:    /* NCR5380 ports 0 to 3. */
        case 0x3c00 ... 0x3c03:    /* NCR5380 ports 4 to 7. */
            if (pas16->has_scsi)
                ret = ncr5380_read((port & 0x0003) | ((port & 0x2000) >> 11), ncr);
            break;

        case 0x2401:    /* Board revision */
            ret = 0x00;
            break;

        case 0x4000:
            ret = pas16->timeout_count;
            break;
        case 0x4001:
            ret = pas16->timeout_status;
            break;

        case 0x5c00:
            if (pas16->has_scsi) {
                dev = &scsi_devices[ncr->bus][scsi_bus->target_id];
                if ((scsi_bus->tx_mode == DMA_IN_TX_BUS) &&
                    (pas16->scsi.host_pos < MIN(512, dev->buffer_length))) {
                    ret = pas16->scsi.buffer[pas16->scsi.host_pos++];

                    if (pas16->scsi.host_pos == MIN(512, dev->buffer_length)) {
                        pas16->scsi.status &= ~0x04;
                        if (!pas16->scsi.block_loaded) {
                            ncr->isr |= STATUS_END_OF_DMA;
                            if (ncr->mode & MODE_ENA_EOP_INT) {
                                ncr->irq_ena(ncr, ncr->priv, 1);
                                ncr->isr |= STATUS_INT;
                            }
                            scsi_bus->bus_out |= BUS_CD;
                            scsi_bus->tx_mode = PIO_TX_BUS;
                            timer_stop(&pas16->scsi.drq_timer);
                        } else if (!timer_is_enabled(&pas16->scsi.drq_timer))
                            timer_on_auto(&pas16->scsi.drq_timer, 1.0);
                    }
                }
            }
            break;
        case 0x5c01:
            if (pas16->has_scsi) {
                /* Bits 0-6 must absolutely be set for SCSI hard disk drivers to work. */
                ret = (((scsi_bus->tx_mode != PIO_TX_BUS) && (pas16->scsi.status & 0x04)) << 7) | 0x7f;
                if ((scsi_bus->tx_mode == PIO_TX_BUS) && !(ret & 0x80))
                    ret |= 0x80;

                if ((pas16->scsi.status & 0x06) == 0x00)
                    ret = 0x00;

                pas16_log("%04X:%08X: Port %04x read ret=%02x, status=%02x, txmode=%x.\n", CS, cpu_state.pc, port + 0x388, ret, pas16->scsi.status & 0x06, scsi_bus->tx_mode);
            }
            break;
        case 0x5c03:
            if (pas16->has_scsi)
                ret = ncr->irq_state << 7;
            break;

        case 0x7c01:
            ret = pas16->enhancedscsi & ~0x01;
            break;

        case 0xbc00:
            ret = pas16->waitstates;
            break;
        case 0xbc02:
            ret = pas16->prescale_div;
            break;

        case 0xec03:
            ret = 0x07;
            break;

        case 0xfc00:    /* Board model */
            ret = 0x01;
            break;
        case 0xfc03:    /* Master mode read */
            /* AT bus, XT/AT timing */
            ret = 0x11;
            break;

        default:
            break;
    }
    pas16_log("[%04X:%08X] PAS: [R] %04X (%04X) = %02X\n",
              CS, cpu_state.pc, port + 0x388, port, ret);

    return ret;
}

static uint8_t
pas16_in(uint16_t port, void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;
    ncr_t *ncr = &pas16->scsi.ncr;
    scsi_bus_t *scsi_bus = &ncr->scsibus;
    scsi_device_t *dev = NULL;
    uint8_t  ret   = 0xff;

    port -= pas16->base;

    switch (port) {
        case 0x0000 ... 0x0003:
            ret = pas16->opl.read(port + 0x0388, pas16->opl.priv);
            break;

        case 0x0800:
            ret = pas16->type ? pas16->audio_mixer : 0xff;
            break;
        case 0x0801:
            ret = pas16->irq_stat & 0xdf;
            break;
        case 0x0802:
            ret = pas16->audiofilt;
            break;
        case 0x0803:
            ret = pas16->irq_ena | 0x20;
            pas16_log("IRQ Mask read=%02x.\n", ret);
            break;

        case 0x0c02:
            ret = pas16->pcm_ctrl;
            break;

        case 0x1401:
        case 0x1403:
            ret = pas16->midi_ctrl;
            break;
        case 0x1402:
        case 0x1802:
            ret = 0;
            if (pas16->midi_uart_in) {
                if ((pas16->midi_data == 0xaa) && (pas16->midi_ctrl & 0x04))
                    ret = pas16->midi_data;
                else {
                    ret = pas16->midi_queue[pas16->midi_r];
                    if (pas16->midi_r != pas16->midi_w) {
                        pas16->midi_r++;
                        pas16->midi_r &= 0xff;
                        if (pas16->midi_used > 0)
                            pas16->midi_used--;
                    }
                }
                pas16->midi_stat &= ~0x04;
                pas16_update_irq(pas16);
            }
            break;

        case 0x1800:
            ret = pas16->midi_stat;
            break;
        case 0x1801:
            /* 1B89h encodes both zero and 16 available slots as zero. */
            ret = (pas16->fifo_stat & 0x0f) | (((16 - pas16->midi_tx.count) & 0x0f) << 4);
            break;

        case 0x1c00 ... 0x1c03:    /* NCR5380 ports 0 to 3. */
        case 0x3c00 ... 0x3c03:    /* NCR5380 ports 4 to 7. */
            if (pas16->has_scsi)
                ret = ncr5380_read((port & 0x0003) | ((port & 0x2000) >> 11), ncr);
            break;

        case 0x2401:    /* Board revision */
            ret = 0x00;
            break;

        case 0x4000:
            ret = pas16->timeout_count;
            break;
        case 0x4001:
            ret = pas16->timeout_status;
            break;

        case 0x5c00:
            if (pas16->has_scsi) {
                dev = &scsi_devices[ncr->bus][scsi_bus->target_id];
                if ((scsi_bus->tx_mode == DMA_IN_TX_BUS) &&
                    (pas16->scsi.host_pos < MIN(512, dev->buffer_length))) {
                    ret = pas16->scsi.buffer[pas16->scsi.host_pos++];

                    if (pas16->scsi.host_pos == MIN(512, dev->buffer_length)) {
                        pas16->scsi.status &= ~0x04;
                        if (!pas16->scsi.block_loaded) {
                            ncr->isr |= STATUS_END_OF_DMA;
                            if (ncr->mode & MODE_ENA_EOP_INT) {
                                ncr->irq_ena(ncr, ncr->priv, 1);
                                ncr->isr |= STATUS_INT;
                            }
                            scsi_bus->bus_out |= BUS_CD;
                            scsi_bus->tx_mode = PIO_TX_BUS;
                            timer_stop(&pas16->scsi.drq_timer);
                        } else if (!timer_is_enabled(&pas16->scsi.drq_timer))
                            timer_on_auto(&pas16->scsi.drq_timer, 1.0);
                    }
                }
            }
            break;
        case 0x5c01:
            if (pas16->has_scsi) {
                /* Bits 0-6 must absolutely be set for SCSI hard disk drivers to work. */
                ret = (((scsi_bus->tx_mode != PIO_TX_BUS) && (pas16->scsi.status & 0x04)) << 7) | 0x7f;
                if ((scsi_bus->tx_mode == PIO_TX_BUS) && !(ret & 0x80))
                    ret |= 0x80;

                if ((pas16->scsi.status & 0x06) == 0x00)
                    ret = 0x00;

                pas16_log("%04X:%08X: Port %04x read ret=%02x, status=%02x, txmode=%x.\n", CS, cpu_state.pc, port + 0x388, ret, pas16->scsi.status & 0x06, scsi_bus->tx_mode);
            }
            break;
        case 0x5c03:
            if (pas16->has_scsi)
                ret = ncr->irq_state << 7;
            break;

        case 0x7c01:
            ret = pas16->enhancedscsi & ~0x01;
            break;

        case 0x8000:
            ret = pas16->sys_conf_1;
            break;
        case 0x8001:
            ret = pas16->sys_conf_2;
            break;
        case 0x8002:
            ret = pas16->sys_conf_3;
            break;
        case 0x8003:
            ret = pas16->sys_conf_4;
            break;

        case 0xbc00:
            ret = pas16->waitstates;
            break;
        case 0xbc02:
            ret = pas16->prescale_div;
            break;

        case 0xec03:
            /*
               Operation mode 1:
               - 1,0 = CD-ROM (1,1 = SCSI, 1,0 = Sony, 0,0 = N/A);
               -   2 = FM (1 = stereo, 0 = mono);
               -   3 = Code (1 = 16-bit, 0 = 8-bit).
             */
            ret = pas16->type ? pas16->type : 0x07;
            break;

        case 0xf000:
            ret = pas16->io_conf_1;
            break;
        case 0xf001:
            ret = pas16->io_conf_2;
            pas16_log("pas16_in : set PAS DMA %i\n", pas16->dma);
            break;
        case 0xf002:
            ret = pas16->io_conf_3;
            pas16_log("pas16_in : set PAS IRQ %i\n", pas16->irq);
            break;
        case 0xf003:
            ret = pas16->io_conf_4;
            break;

        case 0xf400:
            ret = (pas16->compat & 0xf3);

            if (pas16->dsp.sb_irqm8 || pas16->dsp.sb_irqm16 || pas16->dsp.sb_irqm401)
                ret |= 0x04;

            if (pas16->mpu->mode == M_UART)
                ret |= 0x08;
            break;
        case 0xf401:
            ret = pas16->compat_base;
            break;

        case 0xf802:
            ret = pas16->sb_irqdma;
            break;

        case 0xfc00:    /* Board model */
            /* PAS16 or PASPlus */
            ret = pas16->type ? 0x0c : 0x01;
            break;
        case 0xfc03:    /* Master mode read */
            /* AT bus, XT/AT timing */
            ret = 0x11;
            if (pas16->type)
                ret |= 0x20;
            break;

        default:
            break;
    }

    pas16_log("[%04X:%08X] PAS16: [R] %04X (%04X) = %02X\n",
              CS, cpu_state.pc, port + pas16->base, port, ret);

    return ret;
}

static void
pas16_change_pit_clock_speed(void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;
    pitf_t *pit = (pitf_t *) pas16->pit;

    if (pas16->type && (pas16->sys_conf_1 & 0x02) && pas16->prescale_div) {
        pit_change_pas16_consts((double) pas16->prescale_div);
        if (pas16->sys_conf_3 & 0x02)
            pitf_set_pit_const(pit, PAS16CONST2);
        else
            pitf_set_pit_const(pit, PAS16CONST);
    } else
        pitf_set_pit_const(pit, PITCONST);
}

static void
pas16_io_handler(pas16_t *pas16, int set)
{
    if (pas16->base != 0x0000) {
        for (uint32_t addr = 0x0000; addr <= 0xffff; addr += 0x0400) {
            pas16_log("%04X-%04X: %i\n", pas16->base + addr, pas16->base + addr + 3, set);
            if (addr != 0x1000)
                io_handler(set, pas16->base + addr, 0x0004,
                           pas16_in, NULL, NULL, pas16_out, NULL, NULL, pas16);
            else
                io_handler(set, pas16->base + addr, 0x0001,
                           NULL, NULL, NULL, pas16_out, NULL, NULL, pas16);
        }

        pitf_handler(set, pas16->base + 0x1000, 0x0004, pas16->pit);
    }
}

static void
pas16_reset_pcm(void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;

    pas16->pcm_ctrl = 0x00;

    pas16->stereo_lr = 0;

    pas16->irq_stat &= 0xd7;

    if ((pas16->irq != -1) && !pas16->irq_stat)
        picintc(1 << pas16->irq);
}

static void
lmc1982_recalc(nsc_mixer_t *mixer)
{
    /* LMC1982CIN */
    /* According to the Windows 95 driver, the two volumes are swapped. */
    if ((mixer->lmc1982_regs[LMC1982_REG_ISELECT] & LMC1982_ISELECT_MASK) == LMC1982_ISELECT_I2) {
        switch (mixer->lmc1982_regs[LMC1982_REG_MODE] & LMC1982_MODE_MASK) {
            case LMC1982_MODE_MONO_L:
                mixer->master_l = mixer->master_r = lmc1982_att_2dbstep_6bits[mixer->lmc1982_regs[LMC1982_REG_VOL_R]] / 32767.0;
                break;
            case LMC1982_MODE_STEREO:
                mixer->master_l  = lmc1982_att_2dbstep_6bits[mixer->lmc1982_regs[LMC1982_REG_VOL_R]] / 32767.0;
                mixer->master_r  = lmc1982_att_2dbstep_6bits[mixer->lmc1982_regs[LMC1982_REG_VOL_L]] / 32767.0;
                break;
            case LMC1982_MODE_MONO_R:
            case LMC1982_MODE_MONO_R_2:
                mixer->master_l = mixer->master_r = lmc1982_att_2dbstep_6bits[mixer->lmc1982_regs[LMC1982_REG_VOL_L]] / 32767.0;
                break;
            default:
                mixer->master_l = mixer->master_r = 0.0;
                break;
        }

        mixer->bass      = mixer->lmc1982_regs[LMC1982_REG_BASS] & 0x0f;
        mixer->treble    = mixer->lmc1982_regs[LMC1982_REG_TREBLE] & 0x0f;
    } else {
        mixer->master_l  = mixer->master_r  = 0.0;

        mixer->bass      = 0x06;
        mixer->treble    = 0x06;
    }
}

static void
lmc835_recalc(nsc_mixer_t *mixer)
{
    /* LMC835N */
    /* Channel A (1-7) */
    const double *lmc835_att = (const double *) ((mixer->lmc835_regs[LMC835_REG_MODE] & 0x20) ?
                                                lmc835_att_05dbstep_7bits : lmc835_att_1dbstep_7bits);

    mixer->fm_l      = lmc835_att[mixer->lmc835_regs[LMC835_REG_FM_L] & 0x7f] / 32767.0;
    mixer->imixer_l  = lmc835_att[mixer->lmc835_regs[LMC835_REG_IMIXER_L] & 0x7f] / 32767.0;
    mixer->line_l    = lmc835_att[mixer->lmc835_regs[LMC835_REG_LINE_L] & 0x7f] / 32767.0;
    mixer->cd_l      = lmc835_att[mixer->lmc835_regs[LMC835_REG_CDROM_L] & 0x7f] / 32767.0;
    mixer->mic_l     = lmc835_att[mixer->lmc835_regs[LMC835_REG_MIC_L] & 0x7f] / 32767.0;
    mixer->pcm_l     = lmc835_att[mixer->lmc835_regs[LMC835_REG_PCM_L] & 0x7f] / 32767.0;
    mixer->speaker_l = lmc835_att[mixer->lmc835_regs[LMC835_REG_SPEAKER_L] & 0x7f] / 32767.0;

    /* Channel B (8-e) */
    lmc835_att       = (const double *) ((mixer->lmc835_regs[LMC835_REG_MODE] & 0x08) ?
                                        lmc835_att_05dbstep_7bits : lmc835_att_1dbstep_7bits);

    mixer->fm_r      = lmc835_att[mixer->lmc835_regs[LMC835_REG_FM_R] & 0x7f] / 32767.0;
    mixer->imixer_r  = lmc835_att[mixer->lmc835_regs[LMC835_REG_IMIXER_R] & 0x7f] / 32767.0;
    mixer->line_r    = lmc835_att[mixer->lmc835_regs[LMC835_REG_LINE_R] & 0x7f] / 32767.0;
    mixer->cd_r      = lmc835_att[mixer->lmc835_regs[LMC835_REG_CDROM_R] & 0x7f] / 32767.0;
    mixer->mic_r     = lmc835_att[mixer->lmc835_regs[LMC835_REG_MIC_R] & 0x7f] / 32767.0;
    mixer->pcm_r     = lmc835_att[mixer->lmc835_regs[LMC835_REG_PCM_R] & 0x7f] / 32767.0;
    mixer->speaker_r = lmc835_att[mixer->lmc835_regs[LMC835_REG_SPEAKER_R] & 0x7f] / 32767.0;
}

static void
mv508_mixer_recalc(mv508_mixer_t *mixer)
{
    mixer->fm_l      = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_FM_L]] / 32767.0;
    mixer->fm_r      = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_FM_R]] / 32767.0;
    mixer->imixer_l  = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_IMIXER_L]] / 32767.0;
    mixer->imixer_r  = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_IMIXER_R]] / 32767.0;
    mixer->line_l    = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_LINE_L]] / 32767.0;
    mixer->line_r    = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_LINE_R]] / 32767.0;
    mixer->cd_l      = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_CDROM_L]] / 32767.0;
    mixer->cd_r      = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_CDROM_R]] / 32767.0;
    mixer->mic_l     = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_MIC_L]] / 32767.0;
    mixer->mic_r     = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_MIC_R]] / 32767.0;
    mixer->pcm_l     = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_PCM_L]] / 32767.0;
    mixer->pcm_r     = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_PCM_R]] / 32767.0;
    mixer->speaker_l = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_SPEAKER_L]] / 32767.0;
    mixer->speaker_r = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_SPEAKER_R]] / 32767.0;
    mixer->sb_l      = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_SB_L]] / 32767.0;
    mixer->sb_r      = mva508_att_2dbstep_5bits[mixer->regs[0][MV508_REG_SB_R]] / 32767.0;

    mixer->master_l  = mva508_att_1dbstep_6bits[mixer->regs[2][MV508_REG_MASTER_A_L]] / 32767.0;
    mixer->master_r  = mva508_att_1dbstep_6bits[mixer->regs[2][MV508_REG_MASTER_A_R]] / 32767.0;

    mixer->bass      = mixer->regs[2][MV508_REG_BASS] & 0x0f;
    mixer->treble    = mixer->regs[2][MV508_REG_TREBLE] & 0x0f;
}

static void
pas16_nsc_mixer_reset(nsc_mixer_t *mixer)
{
    mixer->lmc1982_regs[LMC1982_REG_ISELECT] = 0x01;
    mixer->lmc1982_regs[LMC1982_REG_LES]     = 0x00;
    mixer->lmc1982_regs[LMC1982_REG_BASS]    = mixer->lmc1982_regs[LMC1982_REG_TREBLE]  = 0x06;
    mixer->lmc1982_regs[LMC1982_REG_VOL_L]   = mixer->lmc1982_regs[LMC1982_REG_VOL_R]   = 0x00; /*0x28*/ /*Note by TC1995: otherwise the volume gets lowered too much*/
    mixer->lmc1982_regs[LMC1982_REG_MODE]    = 0x05;

    lmc1982_recalc(mixer);

    mixer->lmc835_regs[LMC835_REG_MODE]      = 0x00;

    mixer->lmc835_regs[LMC835_REG_FM_L]      = mixer->lmc835_regs[LMC835_REG_FM_R]      = 0x69;
    mixer->lmc835_regs[LMC835_REG_IMIXER_L]  = mixer->lmc835_regs[LMC835_REG_IMIXER_R]  = 0x29;
    mixer->lmc835_regs[LMC835_REG_LINE_L]    = mixer->lmc835_regs[LMC835_REG_LINE_R]    = 0x69;
    mixer->lmc835_regs[LMC835_REG_CDROM_L]   = mixer->lmc835_regs[LMC835_REG_CDROM_R]   = 0x69;
    mixer->lmc835_regs[LMC835_REG_MIC_L]     = mixer->lmc835_regs[LMC835_REG_MIC_R]     = 0x44;
    mixer->lmc835_regs[LMC835_REG_PCM_L]     = mixer->lmc835_regs[LMC835_REG_PCM_R]     = 0x29;
    mixer->lmc835_regs[LMC835_REG_SPEAKER_L] = mixer->lmc835_regs[LMC835_REG_SPEAKER_R] = 0x06;

    lmc835_recalc(mixer);
}

static void
pas16_mv508_mixer_reset(mv508_mixer_t *mixer)
{
    /* Based on the Linux driver - TODO: The actual card's defaults. */
    mixer->regs[0][MV508_REG_FM_L]       = mixer->regs[0][MV508_REG_FM_R]       = 0x18;
    mixer->regs[0][MV508_REG_IMIXER_L]   = mixer->regs[0][MV508_REG_IMIXER_R]   = 0x1f;
    mixer->regs[0][MV508_REG_LINE_L]     = mixer->regs[0][MV508_REG_LINE_R]     = 0x17;
    mixer->regs[0][MV508_REG_CDROM_L]    = mixer->regs[0][MV508_REG_CDROM_R]    = 0x17;
    mixer->regs[0][MV508_REG_MIC_L]      = mixer->regs[0][MV508_REG_MIC_R]      = 0x17;
    mixer->regs[0][MV508_REG_PCM_L]      = mixer->regs[0][MV508_REG_PCM_R]      = 0x17;
    mixer->regs[0][MV508_REG_SPEAKER_L]  = mixer->regs[0][MV508_REG_SPEAKER_R]  = 0x0f;
    mixer->regs[0][MV508_REG_SB_L]       = mixer->regs[0][MV508_REG_SB_R]       = 0x17;

    mixer->regs[2][MV508_REG_MASTER_A_L] = mixer->regs[2][MV508_REG_MASTER_A_R] = 0x1f;

    mixer->regs[2][MV508_REG_BASS]       = 0x06;
    mixer->regs[2][MV508_REG_TREBLE]     = 0x06;

    mv508_mixer_recalc(mixer);
}

static void
pas16_reset_regs(void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;
    nsc_mixer_t *nsc_mixer = &pas16->nsc_mixer;
    mv508_mixer_t *mv508_mixer = &pas16->mv508_mixer;
    pitf_t *pit = (pitf_t *) pas16->pit;

    if (pas16->irq != -1)
        picintc(1 << pas16->irq);

    pas16->sys_conf_1 &= 0xfd;

    pas16->sys_conf_2 = 0x00;
    pas16->sys_conf_3 = 0x00;

    pas16->prescale_div = 0x00;

    pitf_set_pit_const(pit, PITCONST);

    pas16->audiofilt = 0x00;
    pas16->filter = 0;
    memset(pas16->filter_x, 0, sizeof(pas16->filter_x));
    memset(pas16->filter_y, 0, sizeof(pas16->filter_y));

    pitf_ctr_set_gate(pit, 0, 0);
    pitf_ctr_set_gate(pit, 1, 0);

    pas16_reset_pcm(pas16);
    pas16->dma8_ff = 0;

    midi_tx_reset(&pas16->midi_tx);
    pas16->midi_stat &= ~0x58;
    pas16->irq_ena = 0x00;
    pas16->irq_stat = 0x00;

    if (pas16->type)
        pas16_mv508_mixer_reset(mv508_mixer);
    else
        pas16_nsc_mixer_reset(nsc_mixer);
}

static void
pas16_reset_common(void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;

    pas16_reset_regs(pas16);

    if (pas16->irq != -1)
        picintc(1 << pas16->irq);

    if (!pas16->is_old_pas) {
        pas16_io_handler(pas16, 0);
        pas16->base = 0x0000;
    } else
        pitf_handler(0, 0x388 + 0x1000, 0x0004, pas16->pit);
}

static void
pas16_reset(void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;

    pas16_reset_common(priv);

    pas16->board_id = 0;
    pas16->master_ff = 0;

    pas16->base = 0x0388;
    if (!pas16->is_old_pas) {
        pas16_io_handler(pas16, 1);

        pas16->new_base = 0x0388;

        pas16->sb_compat_base = 0x0220;
        pas16->compat = 0x02;
        pas16->compat_base = 0x02;
        sb_dsp_setaddr(&pas16->dsp, pas16->sb_compat_base);
    } else
        pitf_handler(1, 0x388 + 0x1000, 0x0004, pas16->pit);
}

static int
pas16_irq_convert(uint8_t val)
{
    int ret = val;

    if (ret == 0)
        ret = -1;
    else if (ret <= 6)
        ret++;
    else if (ret < 0x0b)
        ret += 3;
    else
        ret += 4;

    return ret;
}

static void
lmc1982_update_reg(nsc_mixer_t *mixer)
{
    pas16_log("LMC1982CIN register %02X = %04X\n",
              mixer->im_data[LMC1982_ADDR], mixer->im_data[LMC1982_DATA]);

    if ((mixer->im_data[LMC1982_ADDR] & LMC1982_REG_MASK) == LMC1982_REG_VALID) {
        mixer->im_data[LMC1982_ADDR] &= ~LMC1982_REG_MASK;
        mixer->lmc1982_regs[mixer->im_data[LMC1982_ADDR]] = mixer->im_data[LMC1982_DATA] & 0xff;
        lmc1982_recalc(mixer);
    }

    mixer->im_state = STATE_SM_IDLE;
}

static void
lmc835_update_reg(nsc_mixer_t *mixer)
{
    pas16_log("LMC835N register %02X = %02X\n",
              mixer->im_data[LMC835_ADDR], mixer->im_data[LMC835_DATA]);

    mixer->lmc835_regs[LMC835_REG_MODE] = mixer->im_data[LMC835_ADDR] & 0xf0;
    mixer->im_data[LMC835_ADDR] &= 0x0f;
    if ((mixer->im_data[LMC835_ADDR] >= 0x01) && (mixer->im_data[LMC835_ADDR] <= 0x0e))
        mixer->lmc835_regs[mixer->im_data[LMC835_ADDR] & 0x0f] = mixer->im_data[LMC835_DATA];
    lmc835_recalc(mixer);
}

static void
pas16_scsi_callback(void *priv)
{
    pas16_t *       pas16      = (pas16_t *) priv;
    ncr_t          *ncr        = &pas16->scsi.ncr;
    scsi_bus_t     *scsi_bus   = &ncr->scsibus;
    scsi_device_t  *dev        = &scsi_devices[ncr->bus][scsi_bus->target_id];
    int             bus;
    uint8_t         c;
    uint8_t         temp;
    uint8_t         status;
    double          period     = scsi_bus->period / ((dev->buffer_length > 2048) ? 60.0 : 3.0);

    if (scsi_bus->tx_mode != PIO_TX_BUS) {
        if (period >= 10.0)
            timer_on_auto(&pas16->scsi.drq_timer, period);
        else
            timer_on_auto(&pas16->scsi.drq_timer, 10.0);
    }

    if (scsi_bus->data_wait & 1) {
        scsi_bus->clear_req = 3;
        scsi_bus->data_wait &= ~1;
    }

    if (scsi_bus->tx_mode == PIO_TX_BUS) {
        pas16_log("Timer CMD=%02x.\n", scsi_bus->command[0]);
        return;
    }


    switch (scsi_bus->tx_mode) {
        case DMA_OUT_TX_BUS:
            if (pas16->scsi.host_pos < MIN(512, dev->buffer_length))
                break;

            if (!pas16->scsi.block_loaded)
                break;

            while (1) {
                for (c = 0; c < 10; c++) {
                    status = scsi_bus_read(scsi_bus);
                    if (status & BUS_REQ)
                        break;
                }

                /* Data ready. */
                temp = pas16->scsi.buffer[pas16->scsi.pos];

                bus = ncr5380_get_bus_host(ncr) & ~BUS_DATAMASK;
                bus |= BUS_SETDATA(temp);

                scsi_bus_update(scsi_bus, bus | BUS_ACK);
                scsi_bus_update(scsi_bus, bus & ~BUS_ACK);

                pas16->scsi.pos++;

                if (pas16->scsi.pos == MIN(512, dev->buffer_length)) {
                    pas16->scsi.status |= 0x04;
                    pas16->scsi.status &= ~0x02;
                    pas16->scsi.pos = 0;
                    pas16->scsi.host_pos = 0;
                    if (scsi_bus->data_pos >= dev->buffer_length) {
                        pas16->scsi.block_loaded = 0;
                        ncr->tcr |= TCR_LAST_BYTE_SENT;
                        ncr->isr |= STATUS_END_OF_DMA;
                        if (ncr->mode & MODE_ENA_EOP_INT) {
                            ncr->irq_ena(ncr, ncr->priv, 1);
                            ncr->isr |= STATUS_INT;
                        }
                        scsi_bus->tx_mode = PIO_TX_BUS;
                        timer_stop(&pas16->scsi.drq_timer);
                    }
                    break;
                }
            }
            break;

        case DMA_IN_TX_BUS:
            if (pas16->scsi.host_pos < MIN(512, dev->buffer_length))
                break;

            if (!pas16->scsi.block_loaded)
                break;

            while (1) {
                for (c = 0; c < 10; c++) {
                    status = scsi_bus_read(scsi_bus);
                    if (status & BUS_REQ)
                        break;
                }
                /* Data ready. */
                bus = scsi_bus_read(scsi_bus);
                temp = BUS_GETDATA(bus);

                bus = ncr5380_get_bus_host(ncr);

                scsi_bus_update(scsi_bus, bus | BUS_ACK);
                scsi_bus_update(scsi_bus, bus & ~BUS_ACK);

                pas16->scsi.buffer[pas16->scsi.pos++] = temp;

                if (pas16->scsi.pos == MIN(512, dev->buffer_length)) {
                    pas16->scsi.status |= 0x04;
                    pas16->scsi.status &= ~0x02;
                    pas16->scsi.pos      = 0;
                    pas16->scsi.host_pos = 0;
                    if (scsi_bus->data_pos >= dev->buffer_length) {
                        scsi_bus->bus_out |= BUS_REQ;
                        pas16->scsi.block_loaded = 0;
                    }
                    break;
                }
            }
            break;

        default:
            break;
    }

    status = scsi_bus_read(scsi_bus);

    if (!(status & BUS_BSY) && (ncr->mode & MODE_MONITOR_BUSY)) {
        pas16_log("Updating DMA\n");
        ncr->mode &= ~MODE_DMA;
        scsi_bus->tx_mode = PIO_TX_BUS;
        pas16->scsi.block_loaded = 0;
    }

    pas16_log("TimeOutStatus=%02x, status=%02x.\n", pas16->timeout_status, pas16->scsi.status);
    if ((scsi_bus->tx_mode != PIO_TX_BUS) && (pas16->scsi.status & 0x04)) {
        timer_stop(&pas16->scsi_timer);
        pas16->timeout_status &= 0x7f;
    }
}

static void
pas16_timeout_callback(void *priv)
{
    pas16_t *      pas16       = (pas16_t *) priv;

    pas16->timeout_status |= 0x80;

    if ((pas16->timeout_status & 0x08) && (pas16->irq != -1))
        picint(1 << pas16->irq);

    timer_advance_u64(&pas16->scsi_timer, (pas16->timeout_count & 0x3f) * PASSCSICONST);
}

static void
pas_out(uint16_t port, uint8_t val, void *priv)
{
    pas16_t *      pas16       = (pas16_t *) priv;
    nsc_mixer_t *  nsc_mixer   = &pas16->nsc_mixer;
    ncr_t       *  ncr         = &pas16->scsi.ncr;
    scsi_bus_t  *  scsi_bus    = &ncr->scsibus;
    scsi_device_t *dev         = NULL;
    uint8_t old;

    pas16_log("[%04X:%08X] PAS: [W] %04X (%04X) = %02X\n",
              CS, cpu_state.pc, port, port - 0x388, val);

    port -= 0x388;

    switch (port) {
        case 0x0000 ... 0x0001:
            pas16->opl.write(port + 0x388, val, pas16->opl.priv);
            break;
        case 0x0002 ... 0x0003:
            pas16->opl2.write(port + 0x38A, val, pas16->opl2.priv);
            break;

        case 0x0400 ... 0x0401: /* Alias to write to both OPLs? */
            pas16->opl.write(port + 0x388, val, pas16->opl.priv);
            pas16->opl2.write(port + 0x38A, val, pas16->opl2.priv);
            break;

        case 0x0800:
            switch (nsc_mixer->im_state) {
                default:
                    break;
                case STATE_SM_IDLE:
                    /* Transmission initiated. */
                    if (val & SERIAL_MIXER_IDENT) {
                        if (!(val & SERIAL_MIXER_CLOCK) && (pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                            /* Prepare for receiving LMC835N data. */
                            nsc_mixer->im_data[LMC835_DATA] = 0x0000;
                            nsc_mixer->im_state |= STATE_LMC835_DATA;
                        }
                    } else {
                        if ((pas16->audio_mixer & SERIAL_MIXER_IDENT)) {
                            /*
                               Prepare for receiving the LMC1982CIN address.
                             */
                            nsc_mixer->im_data[LMC1982_ADDR] = 0x0000;
                            nsc_mixer->im_state |= STATE_LMC1982_ADDR;
                        }
                        if ((val & SERIAL_MIXER_CLOCK) && !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                            /*
                               Clock the least siginificant bit of the LMC1982CIN address.
                             */
                            nsc_mixer->im_data[LMC1982_ADDR] |=
                                ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                            nsc_mixer->im_state++;
                        }
                    }
                    break;
                case STATE_LMC1982_ADDR_0:
                    if (val & SERIAL_MIXER_IDENT) {
                        /*
                           IDENT went high in LM1982CIN address state 0,
                           behave as if we were in the idle state.
                         */
                        if (!(val & SERIAL_MIXER_CLOCK) && (pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                            nsc_mixer->im_data[LMC835_DATA] = 0x0000;
                            nsc_mixer->im_state = STATE_LMC835_DATA_0;
                        }
                    } else if ((val & SERIAL_MIXER_CLOCK) &&
                               !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                        /*
                           Clock the least siginificant bit of the LMC1982CIN address.
                         */
                        nsc_mixer->im_data[LMC1982_ADDR] |=
                            ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                        nsc_mixer->im_state++;
                    }
                    break;
                case STATE_LMC1982_ADDR_1 ... STATE_LMC1982_ADDR_7:
                    if ((val & 0x02) && !(pas16->audio_mixer & 0x02)) {
                        /*
                           Clock the next bit of the LMC1982CIN address.
                         */
                        nsc_mixer->im_data[LMC1982_ADDR] |=
                            ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                        nsc_mixer->im_state++;
                    }
                    break;
                case STATE_LMC1982_ADDR_OVER:
                    /*
                       Prepare for receiving the LMC1982CIN data.
                     */
                    nsc_mixer->im_data[LMC1982_DATA] = 0x0000;
                    nsc_mixer->im_state = STATE_LMC1982_DATA_0;
                    break;
                case STATE_LMC1982_DATA_0 ... STATE_LMC1982_DATA_7:
                case STATE_LMC1982_DATA_9 ... STATE_LMC1982_DATA_F:
                    if ((val & SERIAL_MIXER_CLOCK) && !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                        /*
                           Clock the next bit of the LMC1982CIN data.
                         */
                        nsc_mixer->im_data[LMC1982_DATA] |=
                            ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK_W));
                        nsc_mixer->im_state++;
                    }
                    break;
                case STATE_LMC1982_DATA_8:
                    pas16_log("LMC1982_DATA_8: val = %02X, audio_mixer = %02X\n", val, pas16->audio_mixer);
                    if ((val & SERIAL_MIXER_IDENT)) {
                        if (!(pas16->audio_mixer & SERIAL_MIXER_IDENT))
                            /*
                               LMC1982CIN data transfer ended after 8 bits, process the data and
                               reset the state back to idle.
                             */
                            lmc1982_update_reg(nsc_mixer);
                        else if ((val & SERIAL_MIXER_CLOCK) &&
                                 !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                            /*
                               Clock the next bit of the LMC1982CIN data.
                             */
                            nsc_mixer->im_data[LMC1982_DATA] |=
                                ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK_W));
                            nsc_mixer->im_state++;
                        }
                    }
                    break;
                case STATE_LMC1982_DATA_OVER:
                    if ((val & SERIAL_MIXER_IDENT) && !(pas16->audio_mixer & SERIAL_MIXER_IDENT))
                        /*
                           LMC1982CIN data transfer ended, process the data and reset the state
                           back to idle.
                         */
                        lmc1982_update_reg(nsc_mixer);
                    break;
                case STATE_LMC835_DATA_0 ... STATE_LMC835_DATA_7:
                    if ((val & SERIAL_MIXER_CLOCK) && !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                        /*
                           Clock the next bit of the LMC835N data.
                         */
                        nsc_mixer->im_data[LMC835_DATA] |=
                            ((val &  SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                        nsc_mixer->im_state++;
                    }
                    break;
                case STATE_LMC835_DATA_OVER:
                    if ((val & SERIAL_MIXER_STROBE) && !(pas16->audio_mixer & SERIAL_MIXER_STROBE)) {
                        if (nsc_mixer->im_data[LMC835_DATA] & LMC835_FLAG_ADDR)
                            /*
                               The LMC835N data is an address, copy it into its own space for usage
                               when processing it at the end and strip bits 7 (it's the address/data
                               indicator) and 6 (it's a "don't care" bit).
                             */
                            nsc_mixer->im_data[LMC835_ADDR] = nsc_mixer->im_data[LMC835_DATA] & 0x7f;
                        else
                            lmc835_update_reg(nsc_mixer);
                        nsc_mixer->im_state = STATE_SM_IDLE;
                    }
                    break;
            }
            pas16->audio_mixer = val;
            break;
        case 0x0801:
            pas16->irq_stat &= ~val;
            if (pas16->irq != -1)
                picintc(1 << pas16->irq);
            break;
        case 0x0802:
            pas16_update(pas16);

            pitf_ctr_set_gate(pas16->pit, 1, !!(val & 0x80));
            pitf_ctr_set_gate(pas16->pit, 0, !!(val & 0x40));

            pas16->stereo_lr = 0;
            pas16->dma8_ff = 0;

            if ((val & 0x20) && !(pas16->audiofilt & 0x20)) {
                pas16_log("PAS PCM enable, clearing IRQ mask/status\n");
                /* Clear IRQ mask and status bits */
                pas16->irq_ena = 0;
                pas16->irq_stat = 0;
            }

            pas16->audiofilt = val;

            if (val & 0x1f) {
                pas16->filter = 1;
                switch (val & 0x1f) {
                    default:
                        pas16->filter = 0;
                        break;
                    case 0x01:
                        pas16_set_filter_cutoff(pas16, 17897);
                        break;
                    case 0x02:
                        pas16_set_filter_cutoff(pas16, 15909);
                        break;
                    case 0x04:
                        pas16_set_filter_cutoff(pas16, 2982);
                        break;
                    case 0x09:
                        pas16_set_filter_cutoff(pas16, 11931);
                        break;
                    case 0x11:
                        pas16_set_filter_cutoff(pas16, 8948);
                        break;
                    case 0x19:
                        pas16_set_filter_cutoff(pas16, 5965);
                        break;
                }
            } else
                pas16->filter = 0;
            break;
        case 0x0803:
            pas16->irq_ena = val & 0x1f;
            pas16->irq_stat &= ((val & 0x1f) | 0xe0);

            if ((pas16->irq != -1) && !(pas16->irq_stat & 0x1f))
                picintc(1 << pas16->irq);
            break;

        case 0x1000:
            if (val != 0)
                pas16->rate_div = val;
            break;

        case 0x1401:
            old = pas16->ym3802_rgr;
            pas16->ym3802_rgr = val;
            pas16->ym3802_banked_idx = val & 0x0f; /* Bits 3-0 select register bank */
            if ((old == 0x80) && (val == 0x00)) {
                pas16_log("YM3802 reset\n");
                midi_tx_reset(&pas16->midi_tx);
                timer_disable(&pas16->ym3802_gentimer);
                pas16->irq_stat &= 0xef;
                pas16->ym3802_ivr = 0x00;
                pas16->ym3802_isr = 0x00;
                pas16->ym3802_icr = 0x00;
                pas16->ym3802_gen_timer = 0x0000;
                for (int i = 0; i < 0x0a; i++) {
                    pas16->ym3802_reg4_banked[i] = val;
                    pas16->ym3802_reg5_banked[i] = val;
                    pas16->ym3802_reg6_banked[i] = val;
                    pas16->ym3802_reg7_banked[i] = val;
                }
            }
            break;
        case 0x1403:
            pas16->ym3802_icr = val;
            pas_clear_irq(pas16, val);
            pas16_log("YM3802 ICR write: icr = %02X, ivr = %02X, isr = %02X\n", pas16->ym3802_icr, pas16->ym3802_ivr, pas16->ym3802_isr);
            break;

        case 0x1800:
            pas16->ym3802_reg4_banked[pas16->ym3802_banked_idx] = val;
            if (pas16->ym3802_banked_idx == 0x00)
                pas16->ym3802_ivr = (val & 0xe0) | (pas16->ym3802_ivr & 0x1f);
            if (pas16->ym3802_banked_idx == 0x08)
                pas16->ym3802_gen_timer = (pas16->ym3802_gen_timer & 0x3f00) | val;
            break;
        case 0x1801:
            pas16->ym3802_reg5_banked[pas16->ym3802_banked_idx] = val;
            if ((pas16->ym3802_banked_idx == 5) && (val & 0x80)) {
                midi_tx_reset(&pas16->midi_tx);
                pas_clear_irq(pas16, 0x40);
            }
            if (pas16->ym3802_banked_idx == 0x08) {
                pas16->ym3802_gen_timer = (pas16->ym3802_gen_timer & 0x00ff) | ((val & 0x3f) << 8);
                if (val & 0x80)
                    timer_set_delay_u64(&pas16->ym3802_gentimer, (pas16->ym3802_gen_timer * 8 * TIMER_USEC));
            }
            break;
        case 0x1802:
            pas16->ym3802_reg6_banked[pas16->ym3802_banked_idx] = val;
            if (pas16->ym3802_banked_idx == 0x05) {
                if (pas16->ym3802_reg5_banked[0x05] & 0x01) {
                    pas16_log("MIDI data out %02X\n", val);
                    midi_tx_write(&pas16->midi_tx, val);
                    pas_tx_update(pas16);
                }
            }
            break;
        case 0x1803:
            pas16->ym3802_reg7_banked[pas16->ym3802_banked_idx] = val;
            break;

        case 0x0c00:
        case 0x0c01:
            pas16_update(pas16);
            break;
        case 0x0c02:
            if ((val & PAS16_PCM_ENA) && !(pas16->pcm_ctrl & PAS16_PCM_ENA)) {
                /* Guess */
                pas16->stereo_lr = 0;
                pas16->irq_stat &= 0xd7;
                /* Needed for 8-bit DMA to work correctly on a 16-bit DMA channel. */
                pas16->dma8_ff = 0;
            }

            pas16->pcm_ctrl = val;
            pas16_log("Now in: %s (%02X)\n", (pas16->pcm_ctrl & PAS16_PCM_MONO) ? "Mono" : "Stereo", val);
            break;

        case 0x1c00 ... 0x1c03:    /* NCR5380 ports 0 to 3. */
        case 0x3c00 ... 0x3c03:    /* NCR5380 ports 4 to 7. */
            if (pas16->has_scsi)
                ncr5380_write((port & 0x0003) | ((port & 0x2000) >> 11), val, ncr);
            break;

        case 0x4000:
            if (pas16->has_scsi) {
                pas16->timeout_count = val;
                if (timer_is_enabled(&pas16->scsi_timer))
                    timer_disable(&pas16->scsi_timer);
                if ((val & 0x3f) > 0x00)
                    timer_set_delay_u64(&pas16->scsi_timer, (val & 0x3f) * PASSCSICONST);
            }
            break;

        case 0x4001:
            if (pas16->has_scsi) {
                pas16->timeout_status = val & 0x7f;
                if ((ncr->irq != -1) && (pas16->scsi_irq != -1)) {
                    if (pas16->timeout_status & 0x01)
                        ncr->irq_ena(ncr, ncr->priv, 0);
                }
            }
            break;

        case 0x5c00:
            if (pas16->has_scsi) {
                dev = &scsi_devices[ncr->bus][scsi_bus->target_id];
                if ((pas16->scsi.host_pos < MIN(512, dev->buffer_length)) &&
                    (scsi_bus->tx_mode == DMA_OUT_TX_BUS)) {
                    pas16->scsi.buffer[pas16->scsi.host_pos] = val;
                    pas16->scsi.host_pos++;

                    if (pas16->scsi.host_pos == MIN(512, dev->buffer_length)) {
                        pas16->scsi.status &= ~0x04;
                        timer_on_auto(&pas16->scsi.drq_timer, 1.0);
                    }
                }
            }
            break;
        case 0x5c03:
            if (pas16->has_scsi) {
                if (val & 0x80) {
                    ncr->irq_state = 0;
                    if (ncr->irq != -1)
                        ncr->irq_ena(ncr, ncr->priv, 0);
                }
            }
            break;

        case 0x7c01:
            pas16->enhancedscsi = val;
            break;

        case 0xbc00:
            pas16->waitstates = val;
            break;
        case 0xbc02:
            pas16->prescale_div = val;
            pas16_change_pit_clock_speed(pas16);
            pas16_log("Prescale divider now: %i\n", val);
            break;

        default:
            pas16_log("pas_out : unknown %04X\n", port);
    }
}

static void
pas16_out(uint16_t port, uint8_t val, void *priv)
{
    pas16_t *      pas16       = (pas16_t *) priv;
    nsc_mixer_t *  nsc_mixer   = &pas16->nsc_mixer;
    mv508_mixer_t *mv508_mixer = &pas16->mv508_mixer;
    ncr_t       *  ncr         = &pas16->scsi.ncr;
    scsi_bus_t  *  scsi_bus    = &ncr->scsibus;
    scsi_device_t *dev         = NULL;

    pas16_log("[%04X:%08X] PAS16: [W] %04X (%04X) = %02X\n",
              CS, cpu_state.pc, port, port - pas16->base, val);

    port -= pas16->base;

    switch (port) {
        case 0x0000 ... 0x0003:
            pas16->opl.write(port + 0x0388, val, pas16->opl.priv);
            break;

        case 0x0400 ... 0x0402:
            break;
        case 0x0403:
            if (val & MV508_ADDRESS)
		mv508_mixer->index = val & ~MV508_ADDRESS;
            else {
                uint8_t bank;
                uint8_t mask;

                pas16_log("MVA508 register %02X = %02X\n",
                          mv508_mixer->index, val);

                if (mv508_mixer->index & MV508_MIXER) {
		    bank = !!(val & MV508_INPUT_MIX);
                    mask = bank ? 0x3f : 0x1f;
                } else {
		    bank = 2;
                    mask = 0x3f;
                }

                if (mv508_mixer->index & MV508_CHANNEL)
                    mv508_mixer->regs[bank][mv508_mixer->index] = val & mask;
                else {
                    mv508_mixer->regs[bank][mv508_mixer->index | MV508_LEFT] = val & mask;
                    mv508_mixer->regs[bank][mv508_mixer->index | MV508_RIGHT] = val & mask;
                }

                mv508_mixer_recalc(mv508_mixer);
            }
            break;

        case 0x0800:
            if (pas16->type && !(val & SERIAL_MIXER_RESET_PCM)) {
                pas16->audio_mixer = val;
                pas16_reset_pcm(pas16);
            } else if (!pas16->type) {
                switch (nsc_mixer->im_state) {
                    default:
                        break;
                    case STATE_SM_IDLE:
                        /* Transmission initiated. */
                        if (val & SERIAL_MIXER_IDENT) {
                            if (!(val & SERIAL_MIXER_CLOCK) && (pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                                /* Prepare for receiving LMC835N data. */
                                nsc_mixer->im_data[LMC835_DATA] = 0x0000;
                                nsc_mixer->im_state |= STATE_LMC835_DATA;
                            }
                        } else {
                            if ((pas16->audio_mixer & SERIAL_MIXER_IDENT)) {
                                /*
                                   Prepare for receiving the LMC1982CIN address.
                                 */
                                nsc_mixer->im_data[LMC1982_ADDR] = 0x0000;
                                nsc_mixer->im_state |= STATE_LMC1982_ADDR;
                            }
                            if ((val & SERIAL_MIXER_CLOCK) && !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                                /*
                                   Clock the least siginificant bit of the LMC1982CIN address.
                                 */
                                nsc_mixer->im_data[LMC1982_ADDR] |=
                                    ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                                nsc_mixer->im_state++;
                            }
                        }
                        break;
                    case STATE_LMC1982_ADDR_0:
                        if (val & SERIAL_MIXER_IDENT) {
                            /*
                               IDENT went high in LM1982CIN address state 0,
                               behave as if we were in the idle state.
                             */
                            if (!(val & SERIAL_MIXER_CLOCK) && (pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                                nsc_mixer->im_data[LMC835_DATA] = 0x0000;
                                nsc_mixer->im_state = STATE_LMC835_DATA_0;
                            }
                        } else if ((val & SERIAL_MIXER_CLOCK) &&
                                   !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                            /*
                               Clock the least siginificant bit of the LMC1982CIN address.
                             */
                            nsc_mixer->im_data[LMC1982_ADDR] |=
                                ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                            nsc_mixer->im_state++;
                        }
                        break;
                    case STATE_LMC1982_ADDR_1 ... STATE_LMC1982_ADDR_7:
                        if ((val & 0x02) && !(pas16->audio_mixer & 0x02)) {
                            /*
                               Clock the next bit of the LMC1982CIN address.
                             */
                            nsc_mixer->im_data[LMC1982_ADDR] |=
                                ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                            nsc_mixer->im_state++;
                        }
                        break;
                    case STATE_LMC1982_ADDR_OVER:
                        /*
                           Prepare for receiving the LMC1982CIN data.
                         */
                        nsc_mixer->im_data[LMC1982_DATA] = 0x0000;
                        nsc_mixer->im_state = STATE_LMC1982_DATA_0;
                        break;
                    case STATE_LMC1982_DATA_0 ... STATE_LMC1982_DATA_7:
                    case STATE_LMC1982_DATA_9 ... STATE_LMC1982_DATA_F:
                        if ((val & SERIAL_MIXER_CLOCK) && !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                            /*
                               Clock the next bit of the LMC1982CIN data.
                             */
                            nsc_mixer->im_data[LMC1982_DATA] |=
                                ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK_W));
                            nsc_mixer->im_state++;
                        }
                        break;
                    case STATE_LMC1982_DATA_8:
                        if (val & SERIAL_MIXER_IDENT) {
                            if (!(pas16->audio_mixer & SERIAL_MIXER_IDENT))
                                /*
                                   LMC1982CIN data transfer ended after 8 bits, process the data and
                                   reset the state back to idle.
                                 */
                                lmc1982_update_reg(nsc_mixer);
                            else if ((val & SERIAL_MIXER_CLOCK) &&
                                     !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                                /*
                                   Clock the next bit of the LMC1982CIN data.
                                 */
                                nsc_mixer->im_data[LMC1982_DATA] |=
                                    ((val & SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK_W));
                                nsc_mixer->im_state++;
                            }
                        }
                        break;
                    case STATE_LMC1982_DATA_OVER:
                        if ((val & SERIAL_MIXER_IDENT) && !(pas16->audio_mixer & SERIAL_MIXER_IDENT))
                            /*
                               LMC1982CIN data transfer ended, process the data and reset the state
                               back to idle.
                             */
                            lmc1982_update_reg(nsc_mixer);
                        break;
                    case STATE_LMC835_DATA_0 ... STATE_LMC835_DATA_7:
                        if ((val & SERIAL_MIXER_CLOCK) && !(pas16->audio_mixer & SERIAL_MIXER_CLOCK)) {
                            /*
                               Clock the next bit of the LMC835N data.
                             */
                            nsc_mixer->im_data[LMC835_DATA] |=
                                ((val &  SERIAL_MIXER_DATA) << (nsc_mixer->im_state & STATE_DATA_MASK));
                            nsc_mixer->im_state++;
                        }
                        break;
                    case STATE_LMC835_DATA_OVER:
                        if ((val & SERIAL_MIXER_STROBE) && !(pas16->audio_mixer & SERIAL_MIXER_STROBE)) {
                            if (nsc_mixer->im_data[LMC835_DATA] & LMC835_FLAG_ADDR)
                                /*
                                   The LMC835N data is an address, copy it into its own space for usage
                                   when processing it at the end and strip bits 7 (it's the address/data
                                   indicator) and 6 (it's a "don't care" bit).
                                 */
                                nsc_mixer->im_data[LMC835_ADDR] = nsc_mixer->im_data[LMC835_DATA] & 0x7f;
                            else
                                lmc835_update_reg(nsc_mixer);
                            nsc_mixer->im_state = STATE_SM_IDLE;
                        }
                        break;
                }

                pas16->audio_mixer = val;
            }
            break;
        case 0x0801:
            pas16->irq_stat &= ~val;
            if ((pas16->irq != -1) && !(pas16->irq_stat & 0x1f))
                picintc(1 << pas16->irq);
            break;
        case 0x0802:
            pas16_update(pas16);

            pitf_ctr_set_gate(pas16->pit, 1, !!(val & 0x80));
            pitf_ctr_set_gate(pas16->pit, 0, !!(val & 0x40));

            pas16->stereo_lr = 0;
            pas16->dma8_ff = 0;

            pas16->audiofilt = val;

            if (val & 0x1f) {
                pas16->filter = 1;
                switch (val & 0x1f) {
                    default:
                        pas16->filter = 0;
                        break;
                    case 0x01:
                        pas16_set_filter_cutoff(pas16, 17897);
                        break;
                    case 0x02:
                        pas16_set_filter_cutoff(pas16, 15909);
                        break;
                    case 0x04:
                        pas16_set_filter_cutoff(pas16, 2982);
                        break;
                    case 0x09:
                        pas16_set_filter_cutoff(pas16, 11931);
                        break;
                    case 0x11:
                        pas16_set_filter_cutoff(pas16, 8948);
                        break;
                    case 0x19:
                        pas16_set_filter_cutoff(pas16, 5965);
                        break;
                }
            } else
                pas16->filter = 0;
            break;
        case 0x0803:
            pas16->irq_ena = val & 0x1f;
            pas16->irq_stat &= ((val & 0x1f) | 0xe0);

            if ((pas16->irq != -1) && !(pas16->irq_stat & 0x1f))
                picintc(1 << pas16->irq);
            break;

        case 0x1000:
            if (val != 0)
                pas16->rate_div = val;
            break;

        case 0x0c00:
        case 0x0c01:
            pas16_update(pas16);
            break;
        case 0x0c02:
            if ((val & PAS16_PCM_ENA) && !(pas16->pcm_ctrl & PAS16_PCM_ENA)) {
                /* Guess */
                pas16->stereo_lr = 0;
                pas16->irq_stat &= 0xd7;
                /* Needed for 8-bit DMA to work correctly on a 16-bit DMA channel. */
                pas16->dma8_ff = 0;
            }

            pas16->pcm_ctrl = val;
            pas16_log("Now in: %s (%02X)\n", (pas16->pcm_ctrl & PAS16_PCM_MONO) ? "Mono" : "Stereo", val);
            break;

        case 0x1401:
        case 0x1403:
            pas16->midi_ctrl = val;
            if (val & 0x40) {
                midi_tx_reset(&pas16->midi_tx);
                pas16->midi_stat &= ~0x58;
            }
            pas16->midi_uart_out = !(val & 0x40);
            pas16->midi_uart_in = !(val & 0x20) && (val & 0x04);

            pas16_update_irq(pas16);
            break;
        case 0x1402:
        case 0x1802:
            pas16->midi_data = val;
            pas16_log("UART OUT=%d.\n", pas16->midi_uart_out);
            if (pas16->midi_uart_out) {
                if (midi_tx_ready(&pas16->midi_tx))
                    midi_tx_write(&pas16->midi_tx, val);
                else
                    pas16->midi_stat |= 0x40; /* Output FIFO overrun */
            }
            break;

        case 0x1800:
            pas16->midi_stat &= ~val;
            pas16_update_irq(pas16);
            break;
        case 0x1801:
            pas16->fifo_stat = val;
            break;

        case 0x1c00 ... 0x1c03:    /* NCR5380 ports 0 to 3. */
        case 0x3c00 ... 0x3c03:    /* NCR5380 ports 4 to 7. */
            if (pas16->has_scsi)
                ncr5380_write((port & 0x0003) | ((port & 0x2000) >> 11), val, ncr);
            break;

        case 0x4000:
            if (pas16->has_scsi) {
                pas16->timeout_count = val;
                if (timer_is_enabled(&pas16->scsi_timer))
                    timer_disable(&pas16->scsi_timer);
                if ((val & 0x3f) > 0x00)
                    timer_set_delay_u64(&pas16->scsi_timer, (val & 0x3f) * PASSCSICONST);
            }
            break;

        case 0x4001:
            if (pas16->has_scsi) {
                pas16->timeout_status = val & 0x7f;
                if ((ncr->irq != -1) && (pas16->scsi_irq != -1)) {
                    if (pas16->timeout_status & 0x01)
                        ncr->irq_ena(ncr, ncr->priv, 0);
                }
            }
            break;

        case 0x5c00:
            if (pas16->has_scsi) {
                dev = &scsi_devices[ncr->bus][scsi_bus->target_id];
                if ((pas16->scsi.host_pos < MIN(512, dev->buffer_length)) &&
                    (scsi_bus->tx_mode == DMA_OUT_TX_BUS)) {
                    pas16->scsi.buffer[pas16->scsi.host_pos] = val;
                    pas16->scsi.host_pos++;

                    if (pas16->scsi.host_pos == MIN(512, dev->buffer_length)) {
                        pas16->scsi.status &= ~0x04;
                        timer_on_auto(&pas16->scsi.drq_timer, 1.0);
                    }
                }
            }
            break;
        case 0x5c03:
            if (pas16->has_scsi) {
                if (val & 0x80) {
                    ncr->irq_state = 0;
                    if (ncr->irq != -1)
                        ncr->irq_ena(ncr, ncr->priv, 0);
                }
            }
            break;

        case 0x7c01:
            pas16->enhancedscsi = val;
            break;

        case 0x8000:
            if ((val & 0xc0) && !(pas16->sys_conf_1 & 0xc0)) {
                pas16_log("Reset.\n");
                val = 0x00;
                pas16_reset_common(pas16);
                pas16->base = pas16->new_base;
                pas16_io_handler(pas16, 1);
            }

            pas16->sys_conf_1 = val;
            pas16_change_pit_clock_speed(pas16);
            pas16_log("Now in: %s mode\n", (pas16->sys_conf_1 & 0x02) ? "native" : "compatibility");
            break;
        case 0x8001:
            pas16->sys_conf_2 = val;
            pas16_log("Now in: %i bits (%02X)\n",
                      (pas16->sys_conf_2 & 0x04) ? ((pas16->sys_conf_2 & 0x08) ? 12 : 16) : 8, val);
            break;
        case 0x8002:
            pas16->sys_conf_3 = val;
            pas16_change_pit_clock_speed(pas16);
            pas16_log("Use 1.008 MHz clok for PCM: %c\n", (val & 0x02) ? 'Y' : 'N');
            break;
        case 0x8003:
            pas16->sys_conf_4 = val;
            pas16_log("SYSCONF4=%02x.\n", val & 0x20);
            if (pas16->has_scsi && (ncr->irq != -1)) {
                if (!(val & 0x20))
                    ncr->irq_ena(ncr, ncr->priv, 0);
            }
            break;

        case 0xbc00:
            pas16->waitstates = val;
            break;
        case 0xbc02:
            pas16->prescale_div = val;
            pas16_change_pit_clock_speed(pas16);
            pas16_log("Prescale divider now: %i\n", val);
            break;

        case 0xf000:
            pas16->io_conf_1 = val;
            if (pas16->io_conf_1 & 0x40) {
                pas16_log("pas16_out: Enable joystick\n");
                gameport_remap(pas16->gameport, 0x201);
            } else {
                pas16_log("pas16_out: Disable joystick\n");
                gameport_remap(pas16->gameport, 0x0);
            }
            break;
        case 0xf001:
            pas16->io_conf_2 = val;
            pas16->dma       = pas16_dmas[val & 0x7];
            pas16_change_pit_clock_speed(pas16);
            pas16_log("pas16_out : set PAS DMA %i\n", pas16->dma);
            break;
        case 0xf002:
            pas16->io_conf_3 = val;
            if (pas16->irq != -1)
                picintc(1 << pas16->irq);

            pas16->irq       = pas16_irq_convert(val & 0x0f);
            if (pas16->has_scsi) {
                if (ncr->irq != -1)
                    ncr->irq_ena(ncr, ncr->priv, 0);

                ncr->irq  = pas16_scsi_irqs[val >> 4];
                pas16_log("NCR IRQ %d set up, val high nibble=%02x.\n", ncr->irq, val >> 4);
                pas16->scsi_irq = ncr->irq;
            }
            pas16_log("pas16_out : set PAS IRQ %i, val=%02x\n", pas16->irq, val & 0x0f);
            break;
        case 0xf003:
            pas16->io_conf_4 = val;
            break;

        case 0xf400:
            pas16->compat = val & 0xf3;
            pas16_log("PCM compression is now %sabled\n", (val & 0x10) ? "en" : "dis");
            if (pas16->compat & 0x02)
                sb_dsp_setaddr(&pas16->dsp, pas16->sb_compat_base);
            else
                sb_dsp_setaddr(&pas16->dsp, 0);
            if (pas16->compat & 0x01)
                mpu401_change_addr(pas16->mpu, ((pas16->compat_base & 0xf0) | 0x300));
            else
                mpu401_change_addr(pas16->mpu, 0);
            break;
        case 0xf401:
            pas16->compat_base = val;
            pas16->sb_compat_base = ((pas16->compat_base & 0xf) << 4) | 0x200;
            pas16_log("SB Compatibility base: %04X\n", pas16->sb_compat_base);
            if (pas16->compat & 0x02)
                sb_dsp_setaddr(&pas16->dsp, pas16->sb_compat_base);
            if (pas16->compat & 0x01)
                mpu401_change_addr(pas16->mpu, ((pas16->compat_base & 0xf0) | 0x300));
            break;

        case 0xf802:
            pas16->sb_irqdma = val;
            mpu401_setirq(pas16->mpu, pas16_sb_irqs[val & 7]);
            sb_dsp_setirq(&pas16->dsp, pas16_sb_irqs[(val >> 3) & 7]);
            sb_dsp_setdma8(&pas16->dsp, pas16_sb_dmas[(val >> 6) & 3]);
            pas16_log("pas16_out : set SB IRQ %i DMA %i.\n", pas16_sb_irqs[(val >> 3) & 7],
                      pas16_sb_dmas[(val >> 6) & 3]);
            break;

        default:
            pas16_log("pas16_out : unknown %04X\n", port);
    }
}

/*
   8-bit mono:
    - 8-bit DMA : On every timer 0 over, read the 8-bit sample and ctr_clock();
      (One ctr_clock() per timer 0 over)
    - 16-bit DMA: On every even timer 0 over, read two 8-bit samples at once and ctr_clock();
                  On every odd timer 0 over, read the MSB of the previously read sample word.
      (One ctr_clock() per two timer 0 overs)
   8-bit stereo:
    - 8-bit DMA : On every timer 0, read two 8-bit samples and ctr_clock() twice;
      (Two ctr_clock()'s per timer 0 over)
    - 16-bit DMA: On every timer 0, read two 8-bit samples and ctr_clock() once.
      (One ctr_clock() per timer 0 over)
   16-bit mono (to be verified):
    - 8-bit DMA : On every timer 0, read one 16-bit sample and ctr_clock() twice;
      (Two ctr_clock()'s per timer 0 over)
    - 16-bit DMA: On every timer 0, read one 16-bit sample and ctr_clock() once.
      (One ctr_clock() per timer 0 over)
   16-bit stereo:
    - 8-bit DMA : On every timer 0, read one 16-bit sample and ctr_clock() twice;
      (Two ctr_clock()'s per timer 0 over)
    - 16-bit DMA: On every timer 0, read one 16-bit sample and ctr_clock() twice.
      (Two ctr_clock()'s per timer 0 over)

   What we can conclude from this is:
    - Maximum 16 bits per timer 0 over;
    - A 8-bit sample always takes one ctr_clock() tick, unless it has been read
      alongside the previous sample;
    - A 16-bit sample always takes two ctr_clock() ticks.
 */
static uint16_t
pas16_dma_channel_read(pas16_t *pas16, UNUSED(int channel))
{
    int status;
    uint16_t ret;

    if (pas16->pcm_ctrl & PAS16_PCM_DMA_ENA) {
        if (pas16->dma >= 5) {
            dma_channel_advance(pas16->dma);
            status = dma_channel_read_only(pas16->dma);
        } else
            status = dma_channel_read(pas16->dma);
        ret = (status == DMA_NODATA) ? 0x0000 : (status & 0xffff);
    } else
        ret = 0x0000;

    return ret;
}

static uint16_t
pas16_dma_readb(pas16_t *pas16)
{
    const uint16_t ret = pas16_dma_channel_read(pas16, pas16->dma);

    pas16->ticks++;

    return ret;
}

static uint16_t
pas16_dma_readw(pas16_t *pas16, const uint8_t timer1_ticks)
{
    uint16_t ret;

    if (pas16->dma >= 5)
        ret = pas16_dma_channel_read(pas16, pas16->dma);
    else {
        ret = pas16_dma_channel_read(pas16, pas16->dma);
        ret |= (pas16_dma_channel_read(pas16, pas16->dma) << 8);
    }

    pas16->ticks += timer1_ticks;

    return ret;
}

static uint16_t
pas16_readdmab(pas16_t *pas16)
{
    if (pas16->dma >= 5) {
        if (pas16->dma8_ff)
            pas16->dma8_dat >>= 8;
        else
            pas16->dma8_dat = pas16_dma_readb(pas16);

        pas16->dma8_ff = !pas16->dma8_ff;
    } else
        pas16->dma8_dat = pas16_dma_readb(pas16);

    return ((pas16->dma8_dat & 0xff) ^ 0x80) << 8;
}

static uint16_t
pas16_readdmaw_mono(pas16_t *pas16)
{
    const uint16_t ret = pas16_dma_readw(pas16, 1 + (pas16->dma < 5));

    return ret;
}

static uint16_t
pas16_readdmaw_stereo(pas16_t *pas16)
{
    uint16_t ret;
    uint16_t ticks = (1 + (pas16->dma < 5));

    ret = pas16_dma_readw(pas16, ticks);

    return ret;
}

static uint16_t
pas16_readdma_mono(pas16_t *pas16)
{
    uint16_t ret;

    if (pas16->sys_conf_2 & 0x04) {
        ret = pas16_readdmaw_mono(pas16);

        if (pas16->sys_conf_2 & 0x08)
            ret &= 0xfff0;
    } else
        ret = pas16_readdmab(pas16);

    if (pas16->sys_conf_2 & PAS16_SC2_MSBINV)
        ret ^= 0x8000;

    return ret;
}

static uint16_t
pas16_readdma_stereo(pas16_t *pas16)
{
    uint16_t ret;

    if (pas16->sys_conf_2 & 0x04) {
        ret = pas16_readdmaw_stereo(pas16);

        if (pas16->sys_conf_2 & 0x08)
            ret &= 0xfff0;
    } else
        ret = pas16_readdmab(pas16);

    if (pas16->sys_conf_2 & PAS16_SC2_MSBINV)
        ret ^= 0x8000;

    return ret;
}

static void
pas16_record_resync(pas16_t *pas16)
{
    int pos = (pas16->record_pos_write_mic - PAS16_REC_SAFEFTY_MARGIN) & 0xFFFF;

    pas16->record_pos_read = pos;

    for (int i = 0; i < PAS16_REC_SAFEFTY_MARGIN; i++) {
        pas16->record_buffer[pos] = 0;
        pos                     = (pos + 1) & 0xFFFF;
    }
}

static void
pas16_pit_timer0(const int new_out, UNUSED(int old_out), void *priv)
{
    const pitf_t *pit   = (const pitf_t *) priv;
    pas16_t *     pas16 = (pas16_t *) pit->dev_priv;

    uint8_t dma_channel_unreadable = 0;

    if (!pas16->pit->counters[0].gate)
        return;

    if (pas16->pcm_ctrl & 0x10) {
        if ((!dma_channel_readable(pas16->dma)) && !pas16->is_old_pas)
            return;

        if (!dma_channel_readable(pas16->dma))
            dma_channel_unreadable = 1;

        if (!pas16->is_old_pas)
            pas16_update_irq(pas16);

        if (((pas16->pcm_ctrl & PAS16_PCM_ENA) == PAS16_PCM_ENA) && (pit->counters[1].m & 2) && new_out) {
            uint16_t temp;

            /* The output up to now still has the previous sample. */
            pas16_update(pas16);

            pas16->ticks = 0;

            pas16_request_rate(pas16, !(pas16->pcm_ctrl & PAS16_PCM_MONO) && !(pas16->sys_conf_1 & 0x02));

            if (pas16->pcm_ctrl & PAS16_PCM_MONO) {
                temp = pas16_readdma_mono(pas16);

                pas16->pcm_dat_l = pas16->pcm_dat_r = temp;
            } else {
                temp = pas16_readdma_stereo(pas16);

                if (pas16->sys_conf_1 & 0x02) {
                    pas16->pcm_dat_l = temp;

                    temp = pas16_readdma_stereo(pas16);

                    pas16->pcm_dat_r = temp;
                } else {
                    /* The left sample waits for its right one, so that
                       the output always has whole frames. */
                    if (pas16->stereo_lr) {
                        pas16->pcm_dat_l = pas16->pcm_next_l;
                        pas16->pcm_dat_r = temp;
                    } else
                        pas16->pcm_next_l = temp;

                    pas16->stereo_lr = !pas16->stereo_lr;
                    pas16->irq_stat = (pas16->irq_stat & 0xdf) | (pas16->stereo_lr << 5);
                }
            }

            if (dma_channel_unreadable)
                pas16->pcm_dat_l = pas16->pcm_dat_r = 0;

            /* A whole frame is the source's next sample. */
            if ((pas16->pcm_ctrl & PAS16_PCM_MONO) || (pas16->sys_conf_1 & 0x02) || !pas16->stereo_lr)
                sound_source_tick(pas16->src_snd);

            if (pas16->ticks) {
                for (uint16_t i = 0; i < pas16->ticks; i++)
                    pitf_ctr_clock(pas16->pit, 1);

                pas16->ticks = 0;
            }

            pas16->irq_stat |= PAS16_INT_SAMP;
            if (pas16->irq_ena & PAS16_INT_SAMP) {
                pas16_log("INT SAMP.\n");
                if (pas16->irq != -1)
                    picint(1 << pas16->irq);
            }
        }
    } else {
        if (!pas16->is_old_pas)
            pas16_update_irq(pas16);

        if (((pas16->pcm_ctrl & PAS16_PCM_ENA) == PAS16_PCM_ENA) && (pit->counters[1].m & 2) && new_out) {
            const int diff = (int) (int16_t) (pas16->record_pos_write_mic - pas16->record_pos_read);
            if ((diff <= 0) || (diff > PAS16_REC_MAX_MARGIN))
                pas16_record_resync(pas16);

            pas16->ticks = 0;

            if (pas16->pcm_ctrl & PAS16_PCM_MONO) {
                if (pas16->sys_conf_2 & 0x04) {
                    if (pas16->dma >= 5) {
                        dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read]);
                        pas16->ticks++;
                    } else {
                        dma_channel_write(pas16->dma, (pas16->record_buffer[pas16->record_pos_read] & 0xff));
                        dma_channel_write(pas16->dma, (pas16->record_buffer[pas16->record_pos_read] >> 8));
                        pas16->ticks += 2;
                    }
                } else {
                    if ((pas16->dma >= 5) && pas16->dma8_ff) {
                        pas16->dma8_dat |= (pas16->record_buffer[pas16->record_pos_read]) & 0xff00;
                        pas16->dma8_dat ^= 0x8080;
                        dma_channel_write(pas16->dma, pas16->dma8_dat);
                        pas16->ticks++;
                    } else if (pas16->dma >= 5) {
                        pas16->dma8_dat = (pas16->record_buffer[pas16->record_pos_read] >> 8) & 0xff;
                    } else {
                        dma_channel_write(pas16->dma, (pas16->record_buffer[pas16->record_pos_read] >> 8) ^ 0x80);
                        pas16->ticks++;
                    }
                    pas16->dma8_ff = !pas16->dma8_ff;
                }
            } else {
                if (pas16->sys_conf_2 & 0x04) {
                    if (pas16->dma >= 5) {
                        if (!(pas16->sys_conf_1 & 0x02) && (pas16->irq_stat & 0x20))
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read + 1]);
                        else
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read]);
                        pas16->ticks++;
                    } else {
                        if (!(pas16->sys_conf_1 & 0x02) && (pas16->irq_stat & 0x20)) {
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read + 1] & 0xff);
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read + 1] >> 8);
                        } else {
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read] & 0xff);
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read] >> 8);
                        }
                        pas16->ticks += 2;
                    }
                } else {
                    if ((pas16->dma >= 5) && pas16->dma8_ff) {
                        if (!(pas16->sys_conf_1 & 0x02) && (pas16->irq_stat & 0x20))
                            pas16->dma8_dat |= (pas16->record_buffer[pas16->record_pos_read + 1]) & 0xff00;
                        else
                            pas16->dma8_dat |= (pas16->record_buffer[pas16->record_pos_read]) & 0xff00;
                        pas16->dma8_dat ^= 0x8080;
                        dma_channel_write(pas16->dma, pas16->dma8_dat);
                        pas16->ticks++;
                    } else if (pas16->dma >= 5) {
                        if (!(pas16->sys_conf_1 & 0x02) && (pas16->irq_stat & 0x20))
                            pas16->dma8_dat = (pas16->record_buffer[pas16->record_pos_read + 1] >> 8) & 0xff;
                        else
                            pas16->dma8_dat = (pas16->record_buffer[pas16->record_pos_read] >> 8) & 0xff;
                    } else {
                        if (!(pas16->sys_conf_1 & 0x02) && (pas16->irq_stat & 0x20))
                            dma_channel_write(pas16->dma, (pas16->record_buffer[pas16->record_pos_read + 1] >> 8) ^ 0x80);
                        else
                            dma_channel_write(pas16->dma, (pas16->record_buffer[pas16->record_pos_read] >> 8) ^ 0x80);
                        pas16->ticks++;
                    }
                    pas16->dma8_ff = !pas16->dma8_ff;
                }

                if (pas16->sys_conf_1 & 0x02) {
                    if (pas16->sys_conf_2 & 0x04) {
                        if (pas16->dma >= 5) {
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read + 1]);
                            pas16->ticks++;
                        } else {
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read + 1] & 0xff);
                            dma_channel_write(pas16->dma, pas16->record_buffer[pas16->record_pos_read + 1] >> 8);
                            pas16->ticks += 2;
                        }
                    } else {
                        if ((pas16->dma >= 5) && pas16->dma8_ff) {
                            pas16->dma8_dat |= (pas16->record_buffer[pas16->record_pos_read + 1]) & 0xff00;
                            pas16->dma8_dat ^= 0x8080;
                            dma_channel_write(pas16->dma, pas16->dma8_dat);
                            pas16->ticks++;
                        } else if (pas16->dma >= 5) {
                            pas16->dma8_dat = (pas16->record_buffer[pas16->record_pos_read + 1] >> 8) & 0xff;
                        } else {
                            dma_channel_write(pas16->dma, (pas16->record_buffer[pas16->record_pos_read + 1] >> 8) ^ 0x80);
                            pas16->ticks++;
                        }
                        pas16->dma8_ff = !pas16->dma8_ff;
                    }

                } else {
                    pas16->stereo_lr = !pas16->stereo_lr;
                    pas16->irq_stat = (pas16->irq_stat & 0xdf) | (pas16->stereo_lr << 5);
                }
            }
            pas16->record_pos_read += 2;
            pas16->record_pos_read &= 0xFFFF;

            if (pas16->ticks) {
                for (uint16_t i = 0; i < pas16->ticks; i++)
                    pitf_ctr_clock(pas16->pit, 1);

                pas16->ticks = 0;
            }

            pas16->irq_stat |= PAS16_INT_SAMP;
            if (pas16->irq_ena & PAS16_INT_SAMP) {
                pas16_log("INT SAMP.\n");
                if (pas16->irq != -1)
                    picint(1 << pas16->irq);
            }
        }
    }
}

static void
pas16_pit_timer1(const int new_out, UNUSED(int old_out), void *priv)
{
    const pitf_t *pit   = (pitf_t * )priv;
    pas16_t *     pas16 = (pas16_t *) pit->dev_priv;

    if (!pas16->pit->counters[1].gate)
        return;

    /* At new_out = 0, it's in the counter reload phase. */
    if ((pas16->pcm_ctrl & PAS16_PCM_ENA) && (pit->counters[1].m & 2) && new_out) {
        if (pas16->irq_ena & PAS16_INT_PCM) {
            pas16->irq_stat |= PAS16_INT_PCM;
            pas16_log("pas16_pcm_poll : cause IRQ %i %02X\n", pas16->irq, 1 << pas16->irq);
            if (pas16->irq != -1)
                picint(1 << pas16->irq);
        }
    }
}

static void
pas16_out_base(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;

    pas16_log("[%04X:%08X] PAS16: [W] %04X = %02X\n", CS, cpu_state.pc, port, val);

    if (pas16->master_ff && (pas16->board_id == pas16->this_id))
        pas16->new_base = val << 2;
    else if (!pas16->master_ff)
        pas16->board_id = val;

    pas16->master_ff = !pas16->master_ff;
}

static void
pas_input_msg(void *priv, uint8_t *msg, uint32_t len)
{
    pas16_t  *pas16 = (pas16_t *) priv;

    if (pas16->sysex)
        return;

    if (pas16->ym3802_reg5_banked[0x03] & 0x01) {
        pas16->ym3802_reg4_banked[0x03] |= 0x80; /* Set FIFO-Rx Ready flag */

        for (uint32_t i = 0; i < len; i++) {
            pas16_log("Write message %02X to queue\n", msg[i]);
            pas16->midi_queue[pas16->midi_w++] = msg[i];
            pas16->midi_w &= 0xff;
            pas16->midi_used++;
        }

        if (pas16->ym3802_reg6_banked[0x00] & 0x20) /* Check if FIFO-Rx interrupt is enabled */
            pas_update_irq(pas16);
    }
}

static void
pas16_input_msg(void *priv, uint8_t *msg, uint32_t len)
{
    pas16_t  *pas16 = (pas16_t *) priv;

    if (pas16->sysex)
        return;

    if (pas16->midi_uart_in) {
        pas16->midi_stat |= 0x04;

        for (uint32_t i = 0; i < len; i++) {
            pas16->midi_queue[pas16->midi_w++] = msg[i];
            pas16->midi_w &= 0xff;
            pas16->midi_used++;
        }

        pas16_update_irq(pas16);
    }
}

static int
pas16_input_sysex(void *priv, uint8_t *buffer, uint32_t len, int abort)
{
    pas16_t  *pas16 = (pas16_t *) priv;

    if (abort) {
        pas16->sysex = 0;
        return 0;
    }
    pas16->sysex = 1;
    for (uint32_t i = 0; i < len; i++) {
        if (pas16->midi_used >= 255)
            return (int) (len - i);
        pas16->midi_queue[pas16->midi_w++] = buffer[i];
        pas16->midi_w &= 0xff;
        pas16->midi_used++;
    }
    pas16->sysex = 0;
    return 0;
}

static int
pas16_input_remain(void *priv)
{
    pas16_t  *pas16 = (pas16_t *) priv;

    return (256 - pas16->midi_used);
}

static void
pas16_add_music_source(pas16_t *pas16, void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv))
{
    const int *clock;

    pas16->src_music = sound_source_add_stream(I_MUSIC, get_buffer, pas16);
    clock            = sound_source_get_pos_ptr(pas16->src_music);

    if (pas16->opl.set_clock != NULL)
        pas16->opl.set_clock(pas16->opl.priv, clock);
    if (pas16->opl2.set_clock != NULL)
        pas16->opl2.set_clock(pas16->opl2.priv, clock);
}

static void
pas16_update(pas16_t *pas16)
{
    if (!(pas16->audiofilt & PAS16_FILT_MUTE)) {
        for (; pas16->pos < SOUND_CLOCK(pas16->clock, sound_pos_global); pas16->pos++) {
            pas16->pcm_buffer[0][pas16->pos] = 0;
            pas16->pcm_buffer[1][pas16->pos] = 0;
        }
    } else {
        for (; pas16->pos < SOUND_CLOCK(pas16->clock, sound_pos_global); pas16->pos++) {
            pas16->pcm_buffer[0][pas16->pos] = (int16_t) pas16->pcm_dat_l;
            pas16->pcm_buffer[1][pas16->pos] = (int16_t) pas16->pcm_dat_r;
        }
    }
}

#define PAS16_RECORD_CLAMP(x) (((x) < -32768) ? -32768 : (((x) > 32767) ? 32767 : (x)))

/* filter when freq < capture rate */
#define PAS16_RECORD_ANTIALIAS 1

/* nyquist anti alias */
#define PAS16_RECORD_AA_NYQ 0.9

/* audio filter called on filter rate change */
static void
pas16_record_aa_design(pas16_t *pas16, int out_rate, int in_rate)
{
    const double fc    = (PAS16_RECORD_AA_NYQ * 0.5) * ((double) out_rate);
    const double w0    = (2.0 * M_PI * fc) / ((double) in_rate);
    const double cw    = cos(w0);
    const double sw    = sin(w0);
    const double alpha = sw / (2.0 * 0.70710678118654752);
    const double a0    = 1.0 + alpha;

    pas16->record_aa_b0_mic = ((1.0 - cw) / 2.0) / a0;
    pas16->record_aa_b1_mic = (1.0 - cw) / a0;
    pas16->record_aa_b2_mic = pas16->record_aa_b0_mic;
    pas16->record_aa_a1_mic = (-2.0 * cw) / a0;
    pas16->record_aa_a2_mic = (1.0 - alpha) / a0;
}

static double
pas16_record_aa_step(pas16_t *pas16, int ch, double x)
{
    const double y = (pas16->record_aa_b0_mic * x) + pas16->record_aa_z1_mic[ch];

    pas16->record_aa_z1_mic[ch] = (pas16->record_aa_b1_mic * x) - (pas16->record_aa_a1_mic * y)
                                + pas16->record_aa_z2_mic[ch];
    pas16->record_aa_z2_mic[ch] = (pas16->record_aa_b2_mic * x) - (pas16->record_aa_a2_mic * y);

    return y;
}

static void
pas16_put_buffer(int16_t *host, int16_t *line, int len, void *priv)
{
    pas16_t                      *pas16 = (pas16_t *) priv;
    nsc_mixer_t     *nsc_mixer = &pas16->nsc_mixer;
    mv508_mixer_t *mv508_mixer = &pas16->mv508_mixer;

    /* divisor is rate capture device opened at*/
    const int cap_rate = sound_backend_input_get_rate();
    const int denom    = (cap_rate > 0) ? cap_rate : SOUND_FREQ;
    const int rate     = ((pas16->type) ? 882000 : 1193180) / (pas16->rate_div ? pas16->rate_div : 54);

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

    if ((denom != pas16->record_denom_mic) || (rate != pas16->record_rate_mic)) {
        pas16->record_denom_mic      = denom;
        pas16->record_rate_mic       = rate;
        pas16->record_phase_mic      = 0;
        pas16->record_prev_l_mic     = 0;
        pas16->record_prev_r_mic     = 0;
        pas16->record_prev_valid_mic = 0;

        pas16->record_aa_z1_mic[0] = 0.0;
        pas16->record_aa_z1_mic[1] = 0.0;
        pas16->record_aa_z2_mic[0] = 0.0;
        pas16->record_aa_z2_mic[1] = 0.0;
        pas16->record_aa_active_mic = 0;

#if PAS16_RECORD_ANTIALIAS
        /* only when decimating */
        if (rate < denom) {
            pas16_record_aa_design(pas16, rate, denom);
            pas16->record_aa_active_mic = 1;
        }
#endif
    }

    interp = (rate != denom);
    filt   = pas16->record_aa_active_mic;

    gain_l = 8;
    gain_r = 8;

    if (pas16->type) {
        sel_l_mic   = (mv508_mixer->regs[1][0x54] & 0x20) ? 1 : 0;
        sel_l_linel = (mv508_mixer->regs[1][0x52] & 0x20) ? 1 : 0;

        sel_r_mic   = (mv508_mixer->regs[1][0x54] & 0x20) ? 1 : 0;
        sel_r_liner = (mv508_mixer->regs[1][0x52] & 0x20) ? 1 : 0;
    } else {
        sel_l_mic   = (nsc_mixer->lmc835_regs[0x05] & 0x40) ? 1 : 0;
        sel_l_linel = (nsc_mixer->lmc835_regs[0x03] & 0x40) ? 1 : 0;

        sel_r_mic   = (nsc_mixer->lmc835_regs[0x0c] & 0x40) ? 1 : 0;
        sel_r_liner = (nsc_mixer->lmc835_regs[0x0a] & 0x40) ? 1 : 0;
    }
    /* Mute inputs if gain is zero on original PAS, PASTEST relies on this */
    if (pas16->is_old_pas) {
        if (((nsc_mixer->lmc835_regs[0x05] & 0x3f) == 0) && ((nsc_mixer->lmc835_regs[0x0c] & 0x3f) == 0))
            sel_l_mic = sel_r_mic = 0;
        if (((nsc_mixer->lmc835_regs[0x03] & 0x3f) == 0) && ((nsc_mixer->lmc835_regs[0x0a] & 0x3f) == 0))
            sel_l_linel = sel_r_liner = 0;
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
            mix_l = (int32_t) lrint(pas16_record_aa_step(pas16, 0, (double) mix_l));
            mix_r = (int32_t) lrint(pas16_record_aa_step(pas16, 1, (double) mix_r));
        }

        in_l = PAS16_RECORD_CLAMP(mix_l * gain_l);
        in_r = PAS16_RECORD_CLAMP(mix_r * gain_r);

        /* start new device change with first frame in interpolartor queue */
        if (!pas16->record_prev_valid_mic) {
            pas16->record_prev_l_mic     = in_l;
            pas16->record_prev_r_mic     = in_r;
            pas16->record_prev_valid_mic = 1;
        }

        /* phase ticks this forward, while-loop for new samples so they arent dropped */
        pas16->record_phase_mic += rate;
        while (pas16->record_phase_mic >= denom) {
            int32_t out_l;
            int32_t out_r;

            pas16->record_phase_mic -= denom; /* denom tracks input frame vs emitted frame , (rate - phase) / rate */

            if (interp) {

                const int32_t num = rate - pas16->record_phase_mic;

                out_l = pas16->record_prev_l_mic
                        + (int32_t) ((((int64_t) (in_l - pas16->record_prev_l_mic)) * num) / rate);
                out_r = pas16->record_prev_r_mic
                        + (int32_t) ((((int64_t) (in_r - pas16->record_prev_r_mic)) * num) / rate);
            } else {
                out_l = in_l;
                out_r = in_r;
            }

            pas16->record_buffer[pas16->record_pos_write_mic]                = (int16_t) out_l;
            pas16->record_buffer[(pas16->record_pos_write_mic + 1) & 0xffff] = (int16_t) out_r;

            pas16->record_pos_write_mic = (pas16->record_pos_write_mic + 2) & 0xffff;
        }

        pas16->record_prev_l_mic = in_l;
        pas16->record_prev_r_mic = in_r;
    }
}

void
pas_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pas16_t *          pas16   = (pas16_t *) priv;
    const nsc_mixer_t *mixer   = &pas16->nsc_mixer;
    double             bass_treble;

    pas16_check_filter_rate(pas16);
    pas16_update(pas16);
    for (uint16_t c = 0; c < len * 2; c += 2) {
        double out_l;
        double out_r;

        if (pas16->filter) {
            /* We divide by 3 to get the volume down to normal. */
            out_l = pas16_filter(pas16, 0, (double) pas16->pcm_buffer[0][c >> 1]) * mixer->pcm_l;
            out_r = pas16_filter(pas16, 1, (double) pas16->pcm_buffer[1][c >> 1]) * mixer->pcm_r;
        } else {
            out_l = ((double) pas16->pcm_buffer[0][c >> 1]) * mixer->pcm_l;
            out_r = ((double) pas16->pcm_buffer[1][c >> 1]) * mixer->pcm_r;
        }

        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(0, 0, out_l) * bass_treble);
                out_r += (low_iir(0, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(0, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(0, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(0, 0, out_l) * bass_treble);
                out_r += (high_iir(0, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(0, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(0, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->pos = 0;
}

void
pasplus_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pas16_t *          pas16   = (pas16_t *) priv;
    const nsc_mixer_t *mixer   = &pas16->nsc_mixer;
    double             bass_treble;

    pas16_check_filter_rate(pas16);
    pas16_update(pas16);
    for (uint16_t c = 0; c < len * 2; c += 2) {
        double out_l = 0.0;
        double out_r = 0.0;

        if (pas16->filter) {
            /* We divide by 3 to get the volume down to normal. */
            out_l += pas16_filter(pas16, 0, (double) pas16->pcm_buffer[0][c >> 1]) * mixer->pcm_l;
            out_r += pas16_filter(pas16, 1, (double) pas16->pcm_buffer[1][c >> 1]) * mixer->pcm_r;
        } else {
            out_l += ((double) pas16->pcm_buffer[0][c >> 1]) * mixer->pcm_l;
            out_r += ((double) pas16->pcm_buffer[1][c >> 1]) * mixer->pcm_r;
        }

        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(0, 0, out_l) * bass_treble);
                out_r += (low_iir(0, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(0, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(0, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(0, 0, out_l) * bass_treble);
                out_r += (high_iir(0, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(0, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(0, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->pos = 0;
}

void
pasplus_get_sb_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pas16_t *          pas16   = (pas16_t *) priv;
    const nsc_mixer_t *mixer   = &pas16->nsc_mixer;
    double             bass_treble;

    sb_dsp_update(&pas16->dsp);
    for (uint16_t c = 0; c < len * 2; c += 2) {
        double out_l = pas16->dsp.buffer[c];
        double out_r = pas16->dsp.buffer[c + 1];

        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(2, 0, out_l) * bass_treble);
                out_r += (low_iir(2, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(2, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(2, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(2, 0, out_l) * bass_treble);
                out_r += (high_iir(2, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(2, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(2, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->dsp.pos = 0;
}

void
pasplus_get_music_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    const pas16_t *    pas16   = (const pas16_t *) priv;
    const nsc_mixer_t *mixer   = &pas16->nsc_mixer;
    const int32_t *    opl_buf = pas16->opl.update(pas16->opl.priv);
    double             bass_treble;

    for (uint16_t c = 0; c < len * 2; c += 2) {
        double out_l = (((double) opl_buf[c]) * mixer->fm_l) * 7.7171630859375;
        double out_r = (((double) opl_buf[c + 1]) * mixer->fm_r) * 7.7171630859375;

        /* TODO: recording CD, Mic with AGC or line in. Note: mic volume does not affect recording. */
        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(1, 0, out_l) * bass_treble);
                out_r += (low_iir(1, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(1, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(1, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(1, 0, out_l) * bass_treble);
                out_r += (high_iir(1, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(1, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(1, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->opl.reset_buffer(pas16->opl.priv);
}

void
pasplus_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const pas16_t *    pas16  = (const pas16_t *) priv;
    const nsc_mixer_t *mixer  = &pas16->nsc_mixer;
    const double       cd     = channel ? mixer->cd_r : mixer->cd_l;
    const double       master = channel ? mixer->master_r : mixer->master_l;
    const int32_t      bass   = mixer->bass;
    const int32_t      treble = mixer->treble;
    double             c      = (*buffer) * cd * master;
    double             bass_treble;

    /* This is not exactly how one does bass/treble controls, but the end result is like it.
       A better implementation would reduce the CPU usage. */
    if (bass != 6) {
        bass_treble = lmc1982_bass_treble_4bits[bass];

        if (bass > 6)
            c += (low_iir(2, channel, c) * bass_treble);
        else
            c = (c * bass_treble + low_cut_iir(2, channel, c) * (1.0 - bass_treble));
    }

    if (treble != 6) {
        bass_treble = lmc1982_bass_treble_4bits[treble];

        if (treble > 6)
            c += (high_iir(2, channel, c) * bass_treble);
        else
            c = (c * bass_treble + high_cut_iir(2, channel, c) * (1.0 - bass_treble));
    }

    *buffer = c;
}

/* Line In into the output mix as CD audio goes: the line volume of the
   LMC835 (PAS, PAS Plus) or MV508 (PAS 16), then the master. */
static void
pas16_line_gain(void *priv, double *l, double *r)
{
    const pas16_t *pas16 = (const pas16_t *) priv;

    if (pas16->type) {
        const mv508_mixer_t *mixer = &pas16->mv508_mixer;

        *l = (mixer->line_l / 3.0) * mixer->master_l;
        *r = (mixer->line_r / 3.0) * mixer->master_r;
    } else {
        const nsc_mixer_t *mixer = &pas16->nsc_mixer;

        *l = mixer->line_l * mixer->master_l;
        *r = mixer->line_r * mixer->master_r;
    }
}

void
pasplus_filter_pc_speaker(int channel, double *buffer, void *priv)
{
    const pas16_t *    pas16  =  (pas16_t *) priv;
    const nsc_mixer_t *mixer  = &pas16->nsc_mixer;
    const double       spk    = channel ? mixer->speaker_r : mixer->speaker_l;
    const double       master = channel ? mixer->master_r : mixer->master_l;
    const int32_t      bass   = mixer->bass;
    const int32_t      treble = mixer->treble;
    double             c      = (*buffer) * spk * master;
    double             bass_treble;

    /* This is not exactly how one does bass/treble controls, but the end result is like it.
       A better implementation would reduce the CPU usage. */
    if (bass != 6) {
        bass_treble = lmc1982_bass_treble_4bits[bass];

        if (bass > 6)
            c += (low_iir(3, channel, c) * bass_treble);
        else
            c = (c * bass_treble + low_cut_iir(3, channel, c) * (1.0 - bass_treble));
    }

    if (treble != 6) {
        bass_treble = lmc1982_bass_treble_4bits[treble];

        if (treble > 6)
            c += (high_iir(3, channel, c) * bass_treble);
        else
            c = (c * bass_treble + high_cut_iir(3, channel, c) * (1.0 - bass_treble));
    }

    *buffer = c;
}

void
pas16_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pas16_t *            pas16 =  (pas16_t *) priv;
    const mv508_mixer_t *mixer   = &pas16->mv508_mixer;
    double               bass_treble;

    pas16_check_filter_rate(pas16);
    pas16_update(pas16);
    for (uint16_t c = 0; c < len * 2; c += 2) {
        double out_l = 0.0;
        double out_r = 0.0;

        if (pas16->filter) {
            /* We divide by 3 to get the volume down to normal. */
            out_l += (pas16_filter(pas16, 0, (double) pas16->pcm_buffer[0][c >> 1]) * mixer->pcm_l);
            out_r += (pas16_filter(pas16, 1, (double) pas16->pcm_buffer[1][c >> 1]) * mixer->pcm_r);
        } else {
            out_l += (((double) pas16->pcm_buffer[0][c >> 1]) * mixer->pcm_l);
            out_r += (((double) pas16->pcm_buffer[1][c >> 1]) * mixer->pcm_r);
        }

        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(0, 0, out_l) * bass_treble);
                out_r += (low_iir(0, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(0, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(0, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(0, 0, out_l) * bass_treble);
                out_r += (high_iir(0, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(0, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(0, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->pos = 0;
}

void
pas16_get_sb_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pas16_t *            pas16 =  (pas16_t *) priv;
    const mv508_mixer_t *mixer   = &pas16->mv508_mixer;
    double               bass_treble;

    sb_dsp_update(&pas16->dsp);
    for (uint16_t c = 0; c < len * 2; c += 2) {
        double out_l = (pas16->dsp.buffer[c] * mixer->sb_l) / 3.0;
        double out_r = (pas16->dsp.buffer[c + 1] * mixer->sb_r) / 3.0;

        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(2, 0, out_l) * bass_treble);
                out_r += (low_iir(2, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(2, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(2, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(2, 0, out_l) * bass_treble);
                out_r += (high_iir(2, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(2, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(2, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->dsp.pos = 0;
}

void
pas_get_music_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pas16_t             *pas16    = (pas16_t *) priv;
    const int32_t       *opl_buf  = pas16->opl.update(pas16->opl.priv);
    const int32_t       *opl2_buf = pas16->opl2.update(pas16->opl2.priv);
    const nsc_mixer_t *mixer   = &pas16->nsc_mixer;
    double               bass_treble;

    for (uint16_t c = 0; c < len * 2; c += 2) {
        /* Two chips for LEFT and RIGHT channels.
           Each chip stores data into the LEFT channel only (no sample alternating.) */
        double out_l = (((double) opl_buf[c]) * mixer->fm_l) * 7.7171630859375;
        double out_r = (((double) opl2_buf[c]) * mixer->fm_r) * 7.7171630859375;

        /* TODO: recording CD, Mic with AGC or line in. Note: mic volume does not affect recording. */
        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(1, 0, out_l) * bass_treble);
                out_r += (low_iir(1, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(1, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(1, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(1, 0, out_l) * bass_treble);
                out_r += (high_iir(1, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(1, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(1, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->opl.reset_buffer(pas16->opl.priv);
    pas16->opl2.reset_buffer(pas16->opl2.priv);
}

void
pas16_get_music_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    const pas16_t *      pas16   = (const pas16_t *) priv;
    const mv508_mixer_t *mixer   = &pas16->mv508_mixer;
    const int32_t *      opl_buf = pas16->opl.update(pas16->opl.priv);
    double               bass_treble;

    for (uint16_t c = 0; c < len * 2; c += 2) {
        double out_l = (((double) opl_buf[c]) * mixer->fm_l) * 7.7171630859375;
        double out_r = (((double) opl_buf[c + 1]) * mixer->fm_r) * 7.7171630859375;

        /* TODO: recording CD, Mic with AGC or line in. Note: mic volume does not affect recording. */
        out_l *= mixer->master_l;
        out_r *= mixer->master_r;

        /* This is not exactly how one does bass/treble controls, but the end result is like it.
           A better implementation would reduce the CPU usage. */
        if (mixer->bass != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->bass];

            if (mixer->bass > 6) {
                out_l += (low_iir(1, 0, out_l) * bass_treble);
                out_r += (low_iir(1, 1, out_r) * bass_treble);
            } else if (mixer->bass < 6) {
                out_l = (out_l *bass_treble + low_cut_iir(1, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + low_cut_iir(1, 1, out_r) * (1.0 - bass_treble));
            }
        }

        if (mixer->treble != 6) {
            bass_treble = lmc1982_bass_treble_4bits[mixer->treble];

            if (mixer->treble > 6) {
                out_l += (high_iir(1, 0, out_l) * bass_treble);
                out_r += (high_iir(1, 1, out_r) * bass_treble);
            } else if (mixer->treble < 6) {
                out_l = (out_l *bass_treble + high_cut_iir(1, 0, out_l) * (1.0 - bass_treble));
                out_r = (out_r *bass_treble + high_cut_iir(1, 1, out_r) * (1.0 - bass_treble));
            }
        }

        buffer[c] += (int32_t) out_l;
        buffer[c + 1] += (int32_t) out_r;
    }

    pas16->opl.reset_buffer(pas16->opl.priv);
}

void
pas16_filter_cd_audio(int channel, double *buffer, void *priv)
{
    const pas16_t *      pas16  = (const pas16_t *) priv;
    const mv508_mixer_t *mixer  = &pas16->mv508_mixer;
    const double         cd     = channel ? mixer->cd_r : mixer->cd_l;
    const double         master = channel ? mixer->master_r : mixer->master_l;
    const int32_t        bass   = mixer->bass;
    const int32_t        treble = mixer->treble;
    double               c      = (((*buffer) * cd) / 3.0) * master;
    double               bass_treble;

    /* This is not exactly how one does bass/treble controls, but the end result is like it.
       A better implementation would reduce the CPU usage. */
    if (bass != 6) {
        bass_treble = lmc1982_bass_treble_4bits[bass];

        if (bass > 6)
            c += (low_iir(2, channel, c) * bass_treble);
        else
            c = (c * bass_treble + low_cut_iir(2, channel, c) * (1.0 - bass_treble));
    }

    if (treble != 6) {
        bass_treble = lmc1982_bass_treble_4bits[treble];

        if (treble > 6)
            c += (high_iir(2, channel, c) * bass_treble);
        else
            c = (c * bass_treble + high_cut_iir(2, channel, c) * (1.0 - bass_treble));
    }

    *buffer = c;
}

void
pas16_filter_pc_speaker(int channel, double *buffer, void *priv)
{
    const pas16_t *      pas16  = (const pas16_t *) priv;
    const mv508_mixer_t *mixer  = &pas16->mv508_mixer;
    const double         spk    = channel ? mixer->speaker_r : mixer->speaker_l;
    const double         master = channel ? mixer->master_r : mixer->master_l;
    const int32_t        bass   = mixer->bass;
    const int32_t        treble = mixer->treble;
    double               c      = (((*buffer) * spk) / 3.0) * master;
    double               bass_treble;

    /* This is not exactly how one does bass/treble controls, but the end result is like it.
       A better implementation would reduce the CPU usage. */
    if (bass != 6) {
        bass_treble = lmc1982_bass_treble_4bits[bass];

        if (bass > 6)
            c += (low_iir(3, channel, c) * bass_treble);
        else
            c = (c * bass_treble + low_cut_iir(3, channel, c) * (1.0 - bass_treble));
    }

    if (treble != 6) {
        bass_treble = lmc1982_bass_treble_4bits[treble];

        if (treble > 6)
            c += (high_iir(3, channel, c) * bass_treble);
        else
            c = (c * bass_treble + high_cut_iir(3, channel, c) * (1.0 - bass_treble));
    }

    *buffer = c;
}

static void
pas16_speed_changed(void *priv)
{
    pas16_change_pit_clock_speed(priv);
}

/* Which models carry the SCSI port: all but the 16D. */
static int
pas16_has_scsi(uint8_t type)
{
    return (!type) || (type == 0x0f);
}

static uint32_t
pas16_scsi_buses(const device_t *dev)
{
    return pas16_has_scsi(dev->local & 0xff) ? 1 : 0;
}

static void *
pas_init(UNUSED(const device_t *info))
{
    pas16_t *pas16 = calloc(1, sizeof(pas16_t));
    ncr_t *ncr = &pas16->scsi.ncr;

    pas16->type = 0;
    pas16->is_old_pas = 1;
    pas16->has_scsi = pas16_has_scsi(pas16->type);
    fm_driver_get(FM_YM3812, &pas16->opl);
    fm_driver_get(FM_YM3812, &pas16->opl2);
    pas16->irq = device_get_config_int("irq");
    pas16->dma = device_get_config_int("dma");

    /* Original PAS has a fixed base address of 388h */
    for (uint32_t addr = 0x0000; addr <= 0xffff; addr += 0x0400) {
        pas16_log("%04X-%04X: 1\n", 0x388 + addr, 0x388 + addr + 3);
        if (addr != 0x1000)
            io_handler(1, 0x388 + addr, 0x0004,
                       pas_in, NULL, NULL, pas_out, NULL, NULL, pas16);
        else
                io_handler(1, 0x388 + addr, 0x0001,
                           NULL, NULL, NULL, pas_out, NULL, NULL, pas16);
    }

    if (pas16->has_scsi) {
        scsi_bus_t *scsi_bus;

        ncr->bus = scsi_get_bus();
        scsi_bus = &ncr->scsibus;

        ncr->priv                       = pas16;
        ncr->dma_mode_ext               = pas_scsi_dma_mode_ext;
        ncr->dma_send_ext               = pas_scsi_dma_send_ext;
        ncr->dma_initiator_receive_ext  = pas_scsi_dma_initiator_receive_ext;
        ncr->timer                      = pas_scsi_timer_on_auto;
        ncr->irq_ena                    = pas_scsi_irq_enable;
        scsi_bus->bus_device            = ncr->bus;
        scsi_bus->timer                 = ncr->timer;
        scsi_bus->priv                  = ncr->priv;
        pas16->scsi.status              = 0x00;
        pas16->scsi.host_pos            = 512;

        scsi_bus_set_speed(ncr->bus, 5000000.0);
        scsi_bus->speed = 0.2;
        scsi_bus->divider = 1.0;
        scsi_bus->multi = 1.0;

        for (int i = 0; i < 8; i++)
            scsi_device_reset(&scsi_devices[ncr->bus][i]);

        timer_add(&pas16->scsi.drq_timer, pas16_scsi_callback, pas16, 0);
        timer_add(&pas16->scsi_timer, pas16_timeout_callback, pas16, 0);
        other_scsi_present++;
    }

    pas16->pit = device_add(&i8253_ext_io_fast_device);
    midi_tx_init(&pas16->midi_tx, NULL, 17, pas_tx_update, pas16);
    pas16_reset(pas16);
    pas16->pit->dev_priv = pas16;
    if (pas16->has_scsi) {
        pas16->scsi_irq = -1;
        ncr->irq = pas16->type ? 11 : 7;
    }
    for (uint8_t i = 0; i < 3; i++)
        pitf_ctr_set_gate(pas16->pit, i, 0);

    pitf_ctr_set_out_func(pas16->pit, 0, pas16_pit_timer0);
    pitf_ctr_set_out_func(pas16->pit, 1, pas16_pit_timer1);
    pitf_ctr_set_using_timer(pas16->pit, 0, 1);
    pitf_ctr_set_using_timer(pas16->pit, 1, 0);
    pitf_ctr_set_using_timer(pas16->pit, 2, 0);

    pas16->src_snd = sound_source_add_stream(I_NORMAL, pas_get_buffer, pas16);
    pas16->clock   = sound_source_get_pos_ptr(pas16->src_snd);
    sound_in_add_split_handler(pas16_put_buffer, pas16);
    sound_in_start_input();
    pas16_add_music_source(pas16, pas_get_music_buffer);
    sound_set_cd_audio_filter(pasplus_filter_cd_audio, pas16);
    pas16->line_mon = sound_line_monitor_add(pas16_line_gain, pas16);
    if (device_get_config_int("control_pc_speaker"))
        sound_set_pc_speaker_filter(pasplus_filter_pc_speaker, pas16);

    if (device_get_config_int("receive_input"))
        midi_in_handler(1, pas_input_msg, pas16_input_sysex, pas16_input_remain, pas16);

    for (uint8_t i = 0; i < 16; i++) {
        /* 2 dB per code around flat at 6, as amplitudes: a cut keeps the
           shelf's gain, a boost adds gain - 1 of the band (as the SB16's) */
        if (i < 6)
            lmc1982_bass_treble_4bits[i] = pow(10.0, (-((double) (12 - (i << 1))) / 20.0));
        else if (i == 6)
            lmc1982_bass_treble_4bits[i] = 0.0;
        else if ((i > 6) && (i <= 12))
            lmc1982_bass_treble_4bits[i] = pow(10.0, ((double) ((i - 6) << 1) / 20.0)) - 1.0;
        else
            lmc1982_bass_treble_4bits[i] = pow(10.0, 12.0 / 20.0) - 1.0;
    }

    pas16->audio_mixer = 0x10;

    /* YM3802 timer init */
    timer_add(&pas16->ym3802_gentimer, ym3802_gentimer_poll, pas16, 0);

    /* Gameport init */
    pas16->gameport = gameport_add(&gameport_201_device);

    return pas16;
}

static void *
pas16_init(const device_t *info)
{
    pas16_t *pas16 = calloc(1, sizeof(pas16_t));
    ncr_t *ncr = &pas16->scsi.ncr;

    if (pas16_next > 3) {
        fatal("Attempting to add a Pro Audio Spectrum instance beyond the maximum amount\n");

        free(pas16);
        return NULL;
    }

    pas16->type = info->local & 0xff;
    pas16->has_scsi = pas16_has_scsi(pas16->type);
    fm_driver_get_cs(FM_YMF262, &pas16->opl);
    sb_dsp_set_real_opl(&pas16->dsp, 1);
    sb_dsp_init(&pas16->dsp, SB_DSP_200, SB_SUBTYPE_MVD201, pas16);
    pas16->mpu = (mpu_t *) calloc(1, sizeof(mpu_t));
    mpu401_init(pas16->mpu, 0, 0, M_UART, device_get_config_int("receive_input401"));
    sb_dsp_set_mpu(&pas16->dsp, pas16->mpu);

    pas16->sb_compat_base = 0x0000;

    io_sethandler(0x9a01, 0x0001, NULL, NULL, NULL, pas16_out_base, NULL, NULL, pas16);
    pas16->this_id = 0xbc + pas16_next;

    if (pas16->has_scsi) {
        scsi_bus_t *scsi_bus;

        ncr->bus = scsi_get_bus();
        scsi_bus = &ncr->scsibus;

        ncr->priv                       = pas16;
        ncr->dma_mode_ext               = pas_scsi_dma_mode_ext;
        ncr->dma_send_ext               = pas_scsi_dma_send_ext;
        ncr->dma_initiator_receive_ext  = pas_scsi_dma_initiator_receive_ext;
        ncr->timer                      = pas_scsi_timer_on_auto;
        ncr->irq_ena                    = pas16_scsi_irq_enable;
        scsi_bus->bus_device            = ncr->bus;
        scsi_bus->timer                 = ncr->timer;
        scsi_bus->priv                  = ncr->priv;
        pas16->scsi.status              = 0x00;
        pas16->scsi.host_pos            = 512;

        scsi_bus_set_speed(ncr->bus, 5000000.0);
        scsi_bus->speed = 0.2;
        scsi_bus->divider = 1.0;
        scsi_bus->multi = 1.0;

        for (int i = 0; i < 8; i++)
            scsi_device_reset(&scsi_devices[ncr->bus][i]);

        timer_add(&pas16->scsi.drq_timer, pas16_scsi_callback, pas16, 0);
        timer_add(&pas16->scsi_timer, pas16_timeout_callback, pas16, 0);
        other_scsi_present++;
    }

    pas16->pit = device_add(&i8253_ext_io_fast_device);
    midi_tx_init(&pas16->midi_tx, NULL, 16, pas16_tx_complete, pas16);
    pas16_reset(pas16);
    pas16->pit->dev_priv = pas16;
    pas16->irq = pas16->type ? 10 : 5;
    pas16->io_conf_3 = pas16->type ? 0x07 : 0x04;
    if (pas16->has_scsi) {
        pas16->scsi_irq = -1;
        ncr->irq  = pas16->type ? 11 : 7;
        pas16->io_conf_3 |= (pas16->type ? 0x80 : 0x60);
    }
    pas16->dma = 3;
    for (uint8_t i = 0; i < 3; i++)
        pitf_ctr_set_gate(pas16->pit, i, 0);

    pitf_ctr_set_out_func(pas16->pit, 0, pas16_pit_timer0);
    pitf_ctr_set_out_func(pas16->pit, 1, pas16_pit_timer1);
    pitf_ctr_set_using_timer(pas16->pit, 0, 1);
    pitf_ctr_set_using_timer(pas16->pit, 1, 0);
    pitf_ctr_set_using_timer(pas16->pit, 2, 0);

    if (pas16->type) {
        pas16->src_snd   = sound_source_add_stream(I_NORMAL, pas16_get_buffer, pas16);
        sound_source_set_label(pas16->src_snd, "PCM");
        pas16->clock     = sound_source_get_pos_ptr(pas16->src_snd);
        pas16->src_sb    = sound_source_add_stream(I_NORMAL, pas16_get_sb_buffer, pas16);
    sound_source_set_label(pas16->src_sb, "Sound Blaster");
        pas16->dsp.clock = sound_source_get_pos_ptr(pas16->src_sb);
        sound_in_add_split_handler(pas16_put_buffer, pas16);
        sound_in_start_input();
        pas16_add_music_source(pas16, pas16_get_music_buffer);
        sound_set_cd_audio_filter(pas16_filter_cd_audio, pas16);
        if (device_get_config_int("control_pc_speaker"))
            sound_set_pc_speaker_filter(pas16_filter_pc_speaker, pas16);
    } else {
        pas16->src_snd   = sound_source_add_stream(I_NORMAL, pasplus_get_buffer, pas16);
        sound_source_set_label(pas16->src_snd, "PCM");
        pas16->clock     = sound_source_get_pos_ptr(pas16->src_snd);
        pas16->src_sb    = sound_source_add_stream(I_NORMAL, pasplus_get_sb_buffer, pas16);
    sound_source_set_label(pas16->src_sb, "Sound Blaster");
        pas16->dsp.clock = sound_source_get_pos_ptr(pas16->src_sb);
        sound_in_add_split_handler(pas16_put_buffer, pas16);
        sound_in_start_input();
        pas16_add_music_source(pas16, pasplus_get_music_buffer);
        sound_set_cd_audio_filter(pasplus_filter_cd_audio, pas16);
        if (device_get_config_int("control_pc_speaker"))
            sound_set_pc_speaker_filter(pasplus_filter_pc_speaker, pas16);
    }
    pas16->line_mon = sound_line_monitor_add(pas16_line_gain, pas16);

    if (device_get_config_int("receive_input"))
        midi_in_handler(1, pas16_input_msg, pas16_input_sysex, pas16_input_remain, pas16);

    for (uint8_t i = 0; i < 16; i++) {
        /* 2 dB per code around flat at 6, as amplitudes: a cut keeps the
           shelf's gain, a boost adds gain - 1 of the band (as the SB16's) */
        if (i < 6)
            lmc1982_bass_treble_4bits[i] = pow(10.0, (-((double) (12 - (i << 1))) / 20.0));
        else if (i == 6)
            lmc1982_bass_treble_4bits[i] = 0.0;
        else if ((i > 6) && (i <= 12))
            lmc1982_bass_treble_4bits[i] = pow(10.0, ((double) ((i - 6) << 1) / 20.0)) - 1.0;
        else
            lmc1982_bass_treble_4bits[i] = pow(10.0, 12.0 / 20.0) - 1.0;
    }

    pas16_next++;

    /* Gameport init */
    pas16->gameport = gameport_add(&gameport_pnp_1io_device);
    gameport_remap(pas16->gameport, 0x201);

    return pas16;
}

static void
pas16_close(void *priv)
{
    pas16_t *pas16 = (pas16_t *) priv;

    sound_source_remove(pas16->src_snd);
    sound_source_remove(pas16->src_sb);
    sound_source_remove(pas16->src_music);
    sound_line_monitor_remove(pas16->line_mon);

    free(pas16);

    pas16_next = 0;
}

static const device_config_t pas_config[] = {
    {
        .name           = "irq",
        .description    = "IRQ",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 7,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "IRQ 3",  .value =  3 },
            { .description = "IRQ 5",  .value =  5 },
            { .description = "IRQ 6",  .value =  6 },
            { .description = "IRQ 7",  .value =  7 },
            { .description = ""                    }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "dma",
        .description    = "DMA",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "DMA 1", .value = 1 },
            { .description = "DMA 2", .value = 2 },
            { .description = "DMA 3", .value = 3 },
            { .description = ""                  }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "control_pc_speaker",
        .description    = "Control PC speaker",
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
    { .name = "", .description = "", .type = CONFIG_END }
};

static const device_config_t pas16_config[] = {
    {
        .name           = "control_pc_speaker",
        .description    = "Control PC speaker",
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

const device_t pas_device = {
    .name          = "Media Vision Pro Audio Spectrum",
    .internal_name = "pas",
    .flags         = DEVICE_ISA | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = pas_init,
    .close         = pas16_close,
    .reset         = pas16_reset,
    .available     = NULL,
    .speed_changed = pas16_speed_changed,
    .force_redraw  = NULL,
    .config        = pas_config,
    .short_name    = "PAS",
    .scsi_buses    = pas16_scsi_buses
};

const device_t pasplus_device = {
    .name          = "Media Vision Pro Audio Spectrum Plus",
    .internal_name = "pasplus",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = 0,
    .init          = pas16_init,
    .close         = pas16_close,
    .reset         = pas16_reset,
    .available     = NULL,
    .speed_changed = pas16_speed_changed,
    .force_redraw  = NULL,
    .config        = pas16_config,
    .short_name    = "PAS Plus",
    .scsi_buses    = pas16_scsi_buses
};

const device_t pas16_device = {
    .name          = "Media Vision Pro Audio Spectrum 16",
    .internal_name = "pas16",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = 0x0f,
    .init          = pas16_init,
    .close         = pas16_close,
    .reset         = pas16_reset,
    .available     = NULL,
    .speed_changed = pas16_speed_changed,
    .force_redraw  = NULL,
    .config        = pas16_config,
    .short_name    = "PAS16",
    .scsi_buses    = pas16_scsi_buses
};

const device_t pas16d_device = {
    .name          = "Media Vision Pro Audio Spectrum 16D",
    .internal_name = "pas16d",
    .flags         = DEVICE_ISA16 | DEVICE_AUDIO_IN,
    .local         = 0x0c,
    .init          = pas16_init,
    .close         = pas16_close,
    .reset         = pas16_reset,
    .available     = NULL,
    .speed_changed = pas16_speed_changed,
    .force_redraw  = NULL,
    .config        = pas16_config,
    .short_name    = "PAS16D",
    .scsi_buses    = pas16_scsi_buses
};
