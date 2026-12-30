/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC PC-9801-86 sound board.
 *
 *          A YM2608 (OPNA), plus the board's own 16-bit
 *          PCM engine at A460h-A46Eh: a 32 KiB FIFO feeding a pair of DACs
 *          at one of eight sample clocks, with an interrupt raised when the
 *          FIFO drains below a programmed level.  That second engine is
 *          what PC-98 Windows drivers and later games use; the OPNA alone
 *          is not enough to call the board implemented.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H

#include <86box/86box.h>
#include <86box/device.h>
#include <86box/gameport.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pic.h>
#include <86box/plat_unused.h>
#include <86box/pc98_log.h>
#include <86box/pc98_rom.h>
#include <86box/rom.h>
#include <86box/snd_pc98_opn.h>
#include <86box/sound.h>
#include <86box/timer.h>

#include "snd_pc98_joystick.h"

#define PC98_86_CLOCK    7987000u /* YM2608B, 7.987 MHz */
#define PC98_86_ONBOARD  1u

#define PC98_86_ROM_SIZE 0x4000
#define PC98_86_ROM_ADDR 0x000cc000u /* hardwired on this board */

/* Each list is tried under every ROM directory 86Box is configured with. */
static const char *const pc98_86_rom_bios[] = {
    "roms/machines/pc9801/sound_rx.rom",
    "roms/machines/pc9801_86/sound_rx.rom",
    "roms/sound/pc9801_86/sound_rx.rom",
    "roms/pc9801_86/sound_rx.rom",
    "roms/machines/pc9801/sound_486mu.rom",
    "roms/machines/pc9801_86/sound_486mu.rom",
    "roms/sound/pc9801_86/sound_486mu.rom",
    "roms/pc9801_86/sound_486mu.rom",
    NULL
};

static const char *const pc98_86_rom_adpcm[] = {
    "roms/sound/yamaha/ym2608_adpcm_rom.bin",
    "roms/machines/pc9801/ym2608_adpcm_rom.bin",
    "roms/machines/pc9801_86/ym2608_adpcm_rom.bin",
    "roms/sound/pc9801_86/ym2608_adpcm_rom.bin",
    "roms/sound/ym2608/ym2608_adpcm_rom.bin",
    "roms/ym2608/ym2608_adpcm_rom.bin",
    NULL
};

#define PC98_86_ADPCM_ROM_SIZE 0x2000u

/*
 * The board's PCM FIFO is 32 KiB of RAM, addressed by the low 15 bits of a
 * 16-bit byte count.
 */
#define PC98_86_FIFO_SIZE  32768u
#define PC98_86_FIFO_MASK  0x7fffu
#define PC98_86_COUNT_MASK 0xffffu

/*
 * The A466h attenuator, by four-bit step, in units of
 * PC98_OPN_GAIN_UNITY. It is the mean of two boards' line-out
 * measurements, in dB against step 0:
 *   0.000 -0.913 -2.064 -3.500 -5.280 -7.376 -9.721 -12.317
 *   -15.235 -18.309 -21.450 -24.691 -28.075 -36.407 -63.942 -88.653
 * The boards differ by up to 0.3 dB through step 8 and 2.7 dB at
 * step E. Select 101 (the PCM) and select 000 (the whole OPNA output: FM,
 * SSG, rhythm and ADPCM-B) follow the same law. Bit 4 is ignored, and the
 * other selects change neither of them. (MiSTer_PC9821 docs/probes, PCMVOL,
 * PCMVOL2, PCMVOL3 and ADPCMB2.)
 */
static const int32_t pc98_86_atten_gain[16] = {
    32768, 29499, 25837, 21900, 17842, 14017, 10700, 7936,
    5672,  3981,  2773,  1909,  1293,  496,   21,    1
};

/*
 * The board's analog summing, against the FM. The fundamental of SSG channel
 * A at volume 15 is -10.08 dB against a TL-0 sine, on Spaztron64's 1995
 * PC-9801-86 (Valley Bell's OPN-Measurement v2). The PCM's full-scale sine
 * at step 0 is +15.31 dB (amplitudes). In 86Box's default YM2608 mix these
 * are -13.44 and +18.09 dB, so the SSG is raised by 3.36 dB and the PCM
 * lowered by 2.78 dB. The rhythm (-5.76 against -5.88 dB) and ADPCM-B
 * (+5.92 against +5.76 dB) are summed inside the chip and already agree.
 * (MiSTer_PC9821 docs/probes, SNDTEST-balance, PCMVOL3 and ADPCMB2.)
 */
#define PC98_86_SSG_GAIN 48257
#define PC98_86_PCM_GAIN 23798

/*
 * The SSG's amplitude at each envelope level; volume v plays at level 2v + 1.
 * Volumes 15 to 1 are the mean of two recordings of the same board, in dB:
 *   0.00 -2.54 -5.73 -8.26 -11.36 -13.88 -17.03 -19.57
 *   -22.73 -25.11 -28.42 -31.31 -34.51 -37.46 -43.05
 * The recordings do not play the levels between, so those are placed between
 * their neighbours as MiSTer_PC9821's envelope probes have them (docs/probes,
 * XAUTO*-AUDENV-ssgsteps). Level 1 is silent there.
 */
static const int16_t pc98_86_ssg_levels[32] = {
        0,     0,    71,   115,   165,   220,   265,   308,
      369,   446,   533,   622,   755,   909,  1053,  1196,
     1423,  1721,  2011,  2306,  2758,  3314,  3878,  4432,
     5256,  6326,  7396,  8467, 10132, 12223, 14305, 16382
};

/* A466h selects, bits 7-5. */
#define PC98_86_SEL_OPNA 0u
#define PC98_86_SEL_LINE 2u /* line-in to line-out */
#define PC98_86_SEL_PCM  5u

/* PCM control register, A468h. */
#define PC98_86_CTL_RATE 0x07u
#define PC98_86_CTL_RST  0x08u /* FIFO reset            */
#define PC98_86_CTL_IRQC 0x10u /* interrupt clear       */
#define PC98_86_CTL_IRQE 0x20u /* interrupt enable      */
#define PC98_86_CTL_PAUS 0x40u /* pause                 */
#define PC98_86_CTL_RUN  0x80u /* transfer enable       */

/* PCM mode register, A46Ah: bits 6:4 select width and channels. */
#define PC98_86_MODE_OUT 0x70u

typedef struct pc98_86_t {
    pc98_opn_t *opn;
    void       *src_fm;
    void       *src_pcm;
    const int  *clock_pcm;
    rom_t      *bios;
    int         has_rom;
    int         enabled;
    int         cd_line_in; /* the CD drive is cabled to the line-in */

    uint8_t *adpcm_rom;

    uint16_t base;
    int      irq;
    int      irq_sel;
    int      irq_state;
    uint8_t  opna_addr[2];
    uint8_t  joy_select;
    uint8_t  joy_axis_state;
    uint8_t  joy_alias_addr;
    uint8_t  joy_alias_dir;
    uint8_t  joy_alias_select;
    int      fm_irq;
    int      pcm_irq;  /* A468h bit 4 readback: a FIFO interrupt occurred */
    int      pcm_line; /* the FIFO interrupt output, until acknowledged */

    uint8_t id_mask;
    uint8_t atten[8]; /* A466h attenuation step per select */

    /* PCM engine */
    pc_timer_t dac_timer;
    uint8_t    fifo[PC98_86_FIFO_SIZE];
    uint32_t   head;
    uint32_t   count;    /* 16 bits: may exceed the RAM, see the A46Ch write */
    int        fifo_ovf; /* A466h bit 5: a byte went in past full */
    uint8_t    pcm_ctrl;
    uint8_t    pcm_mode;
    uint8_t    pcm_mute;
    uint32_t   irq_rate;
    int        dac_l;
    int        dac_r;
    int32_t    pcm_buffer[SOUNDBUFLEN * 2];
    uint32_t   pcm_buffer_pos;
    int        initialised;
    double     dac_period_us;
} pc98_86_t;

static pc98_86_t *pc98_86_internal;
static int        pc98_86_internal_enabled = 1;

/*
 * YM2608 PSG Port A bits 7:6 reflect PC-9801-86 SW3/SW4.
 *
 * Config ordering:
 *   0 = INT5
 *   1 = INT6
 *   2 = INT41
 *   3 = INT0
 *
 * PSG encoding:
 *   00 = INT0
 *   01 = INT6
 *   10 = INT41
 *   11 = INT5
 */
static const uint8_t pc98_86_irq_pa_bits[4] = {
    0xc0, /* INT5  */
    0x40, /* INT6  */
    0x80, /* INT41 */
    0x00  /* INT0  */
};
/*
 * PC-98 C-BUS interrupt levels, in 86Box's flattened IRQ numbering, in the
 * order of the board's DSW3/DSW4 pair.
 */
static const int pc98_86_int_irq[4] = {
    12, /* INT5, the factory setting */
    13, /* INT6  */
    10, /* INT41 */
    3   /* INT0  */
};

/* A468h bits 2:0 pick a divisor of 25.4 MHz / 16. */
static const int pc98_86_dac_div[8] = { 36, 48, 72, 96, 144, 192, 288, 384 };

#define PC98_86_DAC_BASE_HZ (25400000.0 / 16.0)

static void
pc98_86_update_irq(pc98_86_t *dev)
{
    const int level = dev->enabled && (dev->fm_irq || (dev->pcm_line && (dev->pcm_ctrl & PC98_86_CTL_IRQE))) ? 1 : 0;

    if (level == dev->irq_state)
        return;
    dev->irq_state = level;

    if (level)
        picint(1u << dev->irq);
    else
        picintc(1u << dev->irq);
}

static void
pc98_86_fm_irq(void *priv, int level)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    dev->fm_irq = dev->enabled ? level : 0;
    pc98_86_update_irq(dev);
}

/* ------------------------------------------------------------------ */
/* PCM FIFO                                                            */
/* ------------------------------------------------------------------ */

static void
pc98_86_pcm_update(pc98_86_t *dev, uint32_t position)
{
    if (position > SOUNDBUFLEN)
        position = SOUNDBUFLEN;

    if (position < dev->pcm_buffer_pos)
        dev->pcm_buffer_pos = 0;

    /* Preserve the DAC output over time. The mixer runs once per output
     * buffer, whereas the FIFO can advance hundreds of times within it.
     * Flush before changing the DACs, attenuation or mute state. */
    const int32_t gain  = (dev->pcm_mute & 1u) ? 0 : pc98_86_atten_gain[dev->atten[PC98_86_SEL_PCM]];
    const int32_t left  = (int32_t) (((int64_t) dev->dac_l * gain * PC98_86_PCM_GAIN) / ((int64_t) PC98_OPN_GAIN_UNITY * PC98_OPN_GAIN_UNITY));
    const int32_t right = (int32_t) (((int64_t) dev->dac_r * gain * PC98_86_PCM_GAIN) / ((int64_t) PC98_OPN_GAIN_UNITY * PC98_OPN_GAIN_UNITY));
    for (; dev->pcm_buffer_pos < position; dev->pcm_buffer_pos++) {
        dev->pcm_buffer[dev->pcm_buffer_pos * 2]     = left;
        dev->pcm_buffer[dev->pcm_buffer_pos * 2 + 1] = right;
    }
}

/* With the CD drive's headphone output cabled to the line-in, the line-in
 * volume sets the CD audio's level. The mixer's CD audio slider still works
 * on top of this, and does the job of the volume knob on the drive. */
static void
pc98_86_filter_cd_audio(UNUSED(int channel), double *buffer, void *priv)
{
    const pc98_86_t *dev = (const pc98_86_t *) priv;

    /* TODO: Replace with the line-in's own curve; this one is the PCM's. */
    *buffer *= (double) pc98_86_atten_gain[dev->atten[PC98_86_SEL_LINE]] / PC98_OPN_GAIN_UNITY;
}

static uint8_t
pc98_86_fifo_pop(pc98_86_t *dev)
{
    uint8_t v;

    /* The read address trails the write address by the count's low 15
     * bits, so once past full the newest bytes come out first, and an
     * empty FIFO reads on through whatever the RAM holds. */
    v          = dev->fifo[(dev->head - dev->count) & PC98_86_FIFO_MASK];
    dev->count = (dev->count - 1u) & PC98_86_COUNT_MASK;
    return v;
}

/* Bytes the DAC takes a frame in the A46Ah format; 1 for no output. */
static uint32_t
pc98_86_frame_bytes(const pc98_86_t *dev)
{
    switch (dev->pcm_mode & PC98_86_MODE_OUT) {
        case 0x30u: /* 16-bit stereo */
            return 4u;
        case 0x70u: /* 8-bit stereo */
        case 0x20u: /* 16-bit left   */
        case 0x10u: /* 16-bit right  */
            return 2u;
        default:
            return 1u;
    }
}

/*
 * A466h bits 7-5: full (exactly 32 KiB), empty, written past full.
 *
 * Empty is less than one frame left, not a count of 0: a count that is not
 * a whole number of frames would otherwise step over 0 and wrap without
 * ever reading empty. In 16-bit stereo, fills of 32769-32771 bytes read
 * empty as 32768 and 32772 do (XAUTO2-XE10-PCMAUD.TXT, d=1-3), so the
 * leftover bytes do not hold it off.
 */
static uint8_t
pc98_86_fifo_flags(const pc98_86_t *dev)
{
    uint8_t v = 0u;

    if (dev->count == PC98_86_FIFO_SIZE)
        v |= 0x80u;
    if (dev->count < pc98_86_frame_bytes(dev))
        v |= 0x40u;
    if (dev->fifo_ovf)
        v |= 0x20u; /* also when playing */
    return v;
}

static int16_t
pc98_86_pcm8_to_s16(uint8_t sample)
{
    /* The PC-9801-86 PCM FIFO carries signed two's-complement 8-bit audio. */
    return (int16_t) ((int16_t) (int8_t) sample * 256);
}

/*
 * One DAC tick.  The mode register's bits 6:4 say how many bytes a frame
 * takes and which side each goes to; an unlisted combination means no PCM
 * output at all, which is also how the board is left after a reset.
 */
static void
pc98_86_dac_transfer(pc98_86_t *dev)
{
    switch (dev->pcm_mode & PC98_86_MODE_OUT) {
        case 0x70u: /* 8-bit stereo */
            dev->dac_l = pc98_86_pcm8_to_s16(pc98_86_fifo_pop(dev));
            dev->dac_r = pc98_86_pcm8_to_s16(pc98_86_fifo_pop(dev));
            break;
        case 0x60u: /* 8-bit left */
            dev->dac_l = pc98_86_pcm8_to_s16(pc98_86_fifo_pop(dev));
            break;
        case 0x50u: /* 8-bit right */
            dev->dac_r = pc98_86_pcm8_to_s16(pc98_86_fifo_pop(dev));
            break;
        case 0x30u:
            { /* 16-bit stereo, high byte first */
                int16_t l = (int16_t) (pc98_86_fifo_pop(dev) << 8);
                l |= (int16_t) pc98_86_fifo_pop(dev);
                int16_t r = (int16_t) (pc98_86_fifo_pop(dev) << 8);
                r |= (int16_t) pc98_86_fifo_pop(dev);
                dev->dac_l = l;
                dev->dac_r = r;
                break;
            }
        case 0x20u:
            { /* 16-bit left */
                int16_t l = (int16_t) (pc98_86_fifo_pop(dev) << 8);
                l |= (int16_t) pc98_86_fifo_pop(dev);
                dev->dac_l = l;
                break;
            }
        case 0x10u:
            { /* 16-bit right */
                int16_t r = (int16_t) (pc98_86_fifo_pop(dev) << 8);
                r |= (int16_t) pc98_86_fifo_pop(dev);
                dev->dac_r = r;
                break;
            }
        default:
            break;
    }
}

/*
 * The FIFO interrupt. The A468h bit 4 flag latches on an event, and only
 * while playing with the interrupt enabled: a drained frame taking the
 * count's low 15 bits onto or past threshold - 1, an A46Ch write bringing
 * them onto it, or playback starting there. Starting below the threshold
 * does not set it, nor do writes while stopped or a change of threshold
 * (MiSTer_PC9821 docs/probes/XAUTO2-XE10-PCMOVF.TXT IRQX, THR, DEEP).
 * Writing bit 4 low clears it.
 *
 * The interrupt line rises with the flag. Disabling the interrupt drops
 * the line, and re-enabling it does not raise it again: the OS/2 Warp
 * driver's handler writes 94h then B4h, never clearing bit 4, and sends
 * EOI with interrupts enabled. Not measured: PCMOVF reads the slave IRR,
 * but the OPNA shares IR12 and held it high throughout (THR irr=90).
 */
static uint32_t
pc98_86_thr_m1(const pc98_86_t *dev)
{
    return (dev->irq_rate - 1u) & PC98_86_FIFO_MASK;
}

static void
pc98_86_pcm_event(pc98_86_t *dev)
{
    dev->pcm_irq = 1;
    if (!dev->pcm_line) {
        dev->pcm_line = 1;
        pc98_86_update_irq(dev);
    }
}

static void
pc98_86_dac_tick(void *priv)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    /* Advance from the scheduled tick, preserving the oscillator phase
     * even when the CPU services this callback slightly late. */
    timer_advance_u64(&dev->dac_timer, (uint64_t) (dev->dac_period_us * TIMER_USEC));

    if ((dev->pcm_ctrl & PC98_86_CTL_PAUS) || !(dev->pcm_ctrl & PC98_86_CTL_RUN))
        return;

    /* A FIFO held in reset does not drain. Kuro no Danshou stops a sample
     * by writing 8Bh and leaving it there, playback bit and all; draining
     * would loop the stale 32 KiB in the RAM until the next sample. */
    if (dev->pcm_ctrl & PC98_86_CTL_RST)
        return;

    /* The DAC drains an empty FIFO too: the count wraps to FFFFh and the
     * read address carries on through the RAM. Dangel's CD-ROM release
     * (Mink, 1996) relies on it: its driver writes 32 KiB with playback
     * stopped, pulses the FIFO reset, then starts playback with the count
     * at 0 and waits for the threshold interrupt, which only the wrapped
     * count can raise. The voice it plays is the 32 KiB already in the
     * RAM. Measured too: XAUTO2-XE10-PCMOVF.TXT IRQX S n=0 tr=3 starts an
     * empty FIFO (one byte a frame at 44100 Hz) and reads bit 4 set at
     * 171242 ARTIC ticks (24577 frames: FFFFh down to threshold - 1) and
     * the empty flag at 456631 (65536 frames). */
    {
        const uint32_t before = dev->count;

        pc98_86_pcm_update(dev, (uint32_t) SOUND_CLOCK(dev->clock_pcm, sound_pos_global));
        pc98_86_dac_transfer(dev);

        if (dev->pcm_ctrl & PC98_86_CTL_IRQE) {
            const uint32_t taken = (before - dev->count) & PC98_86_COUNT_MASK;
            const uint32_t dist  = ((before & PC98_86_FIFO_MASK) - pc98_86_thr_m1(dev)) & PC98_86_FIFO_MASK;

            if (dist && (dist <= taken))
                pc98_86_pcm_event(dev);
        }
    }
}

static void
pc98_86_set_rate(pc98_86_t *dev, uint8_t ctrl)
{
    const double hz = PC98_86_DAC_BASE_HZ / (double) pc98_86_dac_div[ctrl & PC98_86_CTL_RATE];

    dev->dac_period_us = 1000000.0 / hz;
    timer_stop(&dev->dac_timer);
    if (!dev->enabled)
        return;
    timer_on_auto(&dev->dac_timer, dev->dac_period_us);
    sound_source_set_rate(dev->src_pcm, hz);
}

/* ------------------------------------------------------------------ */
/* I/O                                                                 */
/* ------------------------------------------------------------------ */

/*
 * The PC-9801-86 exposes its joystick through YM2608 PSG Port A. The card
 * only returns connector 1 when Port B's joystick select is exactly 10b in
 * bits 7:6; otherwise those pins are electrically idle.
 */

static uint8_t
pc98_86_joystick_read(pc98_86_t *dev, uint8_t select)
{
    /* The -86 exposes connector 1 only, selected by Port B bits 7:6 = 10b. */
    if ((select & 0xc0u) != 0x80u) {
        dev->joy_axis_state = 0;
        return 0x3fu;
    }

    return pc98_sound_joystick(0, &dev->joy_axis_state);
}

/*
 * Some games hardcode the -86's factory 188h joystick access even when the
 * board's OPNA has been moved to 288h. Decode only the PSG Port-B select and
 * Port-A read sequence at 188h in that configuration.
 */
static uint8_t
pc98_86_joystick_alias_in(uint16_t port, void *priv)
{
    pc98_86_t     *dev   = (pc98_86_t *) priv;
    const uint32_t index = (uint32_t) ((port - 0x0188u) >> 1);

    if (!dev->enabled || (port & 1u))
        return 0xffu;

    if ((index == 1u) && (dev->joy_alias_addr == 0x0eu)) {
        uint8_t val = pc98_86_joystick_read(dev, dev->joy_alias_select);
        val |= pc98_86_irq_pa_bits[dev->irq_sel];
        return val;
    }

    return 0xffu;
}

static void
pc98_86_joystick_alias_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86_t     *dev   = (pc98_86_t *) priv;
    const uint32_t index = (uint32_t) ((port - 0x0188u) >> 1);

    if (!dev->enabled || (port & 1u))
        return;

    if (index == 0u) {
        dev->joy_alias_addr = val;
    } else if (index == 1u) {
        if (dev->joy_alias_addr == 0x07u)
            dev->joy_alias_dir = val;
        else if ((dev->joy_alias_addr == 0x0fu) && (dev->joy_alias_dir & 0x80u))
            dev->joy_alias_select = val;
    }
}

static int
pc98_86_opna_enabled(const pc98_86_t *dev)
{
    /* A460h bit 1 cuts the OPNA's ports off. With its built-in sound on, the
     * Xe10's firmware sets it by writing 73h to A460h, and a real one then
     * reads FFh from the board's ports; that the bit is the cause is inferred.
     * The chip runs on: FM and SSG play at the same level on a real Xe10 with
     * the bit set. The timers and the interrupt are assumed to do the same. */
    return dev->enabled && !(dev->id_mask & 2u);
}

static uint8_t
pc98_86_opna_in(uint16_t port, void *priv)
{
    pc98_86_t     *dev   = (pc98_86_t *) priv;
    uint8_t        val   = 0xFF;
    if (!pc98_86_opna_enabled(dev))
        return 0xffu;
    const uint32_t index = (uint32_t) ((port - dev->base) >> 1);
    if (port & 1u)
        return 0xffu;

    /* A460h bit 0 enables the extended OPNA ports. In OPN mode they
     * float high for every read, including PMD's board detection. */
    if ((index >= 2u) && !(dev->id_mask & 1u))
        return 0xffu;

    if ((index == 1u) && (dev->opna_addr[0] == 0x0eu))
        pc98_opn_set_port_a(dev->opn, pc98_86_joystick_read(dev, dev->joy_select));

    val = pc98_opn_read(dev->opn, index);

    if ((index == 1u) && (dev->opna_addr[0] == 0x0eu)) {
        val &= 0x3fu;
        val |= pc98_86_irq_pa_bits[dev->irq_sel];
    }

    return val;
}

static void
pc98_86_opna_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86_t     *dev   = (pc98_86_t *) priv;
    const uint32_t index = (uint32_t) ((port - dev->base) >> 1);
    if (!pc98_86_opna_enabled(dev))
        return;
    if (port & 1u)
        return;
    if ((index >= 2u) && !(dev->id_mask & 1u))
        return;

    if (index == 0u)
        dev->opna_addr[0] = val;
    else if (index == 2u)
        dev->opna_addr[1] = val;
    pc98_opn_write(dev->opn, index, val);

    if ((index == 1u) && (dev->opna_addr[0] == 0x0fu))
        dev->joy_select = pc98_opn_get_port_b(dev->opn);
}

static uint8_t
pc98_86_pcm_in(uint16_t port, void *priv)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    if (!dev->enabled)
        return 0xffu;

    switch (port) {
        case 0xa460u:
            /*
             * Board ID.  Bit 4 reflects the port base, and the low two bits
             * read back the OPNA mask register.  4x means "PC-9801-86 at
             * 188h", which is what drivers look for.  On the PC-9801BX4 and
             * PC-9821Xe10 the built-in sound's ID takes the port while it is
             * on (A460h reads 73h with an -86 board fitted), so stay off the
             * bus then.
             */
            if (pc98_pcm_internal_claims_port(0xa460u))
                return 0xffu;
            return (uint8_t) (0x40u | ((dev->base == 0x0288u) ? 0x10u : 0x00u) | dev->id_mask);

        case 0xa466u:
            {
                uint8_t v = pc98_86_fifo_flags(dev);
                /* The DAC's left/right clock is high for the second half of each frame. */
                const uint64_t half_period = (uint64_t) (dev->dac_period_us * TIMER_USEC / 2.0);
                if (timer_get_remaining_u64(&dev->dac_timer) <= half_period)
                    v |= 0x01u;
                return v;
            }

        case 0xa468u:
            return (uint8_t) (dev->pcm_ctrl | (dev->pcm_irq ? 0x10u : 0x00u));

        case 0xa46au:
            return dev->pcm_mode;

        case 0xa46cu:
            return 0u; /* recording, which this board cannot do */

        case 0xa66eu:
            return dev->pcm_mute;

        default:
            return 0xffu;
    }
}

static void
pc98_86_pcm_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    if (!dev->enabled)
        return;

    switch (port) {
        case 0xa460u:
            if ((dev->id_mask ^ val) & 1u)
                pc98_opn_set_extended(dev->opn, val & 1u);
            dev->id_mask = (uint8_t) (val & 3u);
            break;

        case 0xa466u:
            /* Bits 7-5 select a line, bits 3-0 its attenuation step. */
            pc98_86_pcm_update(dev, (uint32_t) SOUND_CLOCK(dev->clock_pcm, sound_pos_global));
            dev->atten[(val >> 5) & 7u] = (uint8_t) (val & 0x0fu);
            if (((val >> 5) & 7u) == PC98_86_SEL_OPNA)
                pc98_opn_set_output_gain(dev->opn, pc98_86_atten_gain[val & 0x0fu]);
            break;

        case 0xa468u:
            if (((val & PC98_86_CTL_RATE) != (dev->pcm_ctrl & PC98_86_CTL_RATE)) || !dev->initialised)
                pc98_86_set_rate(dev, val);

            /* The FIFO resets as bit 3 goes high, and does not play while
             * it stays high (see pc98_86_dac_tick). That comes from how
             * Kuro no Danshou uses it, not from a probe. Nor is it
             * measured whether A46Ch writes are dropped meanwhile; they
             * are taken here. */
            if ((val & PC98_86_CTL_RST) && !(dev->pcm_ctrl & PC98_86_CTL_RST)) {
                dev->head = dev->count = 0u;
                dev->fifo_ovf          = 0;
            }

            /* Writing bit 4 low clears the flag. Disabling the interrupt
             * also acknowledges the request: the OS/2 Warp driver's handler
             * writes 94h then B4h with bit 4 high and sends EOI with
             * interrupts enabled, so re-enabling must not raise it again. */
            if (!(val & PC98_86_CTL_IRQC))
                dev->pcm_irq = dev->pcm_line = 0;
            if (!(val & PC98_86_CTL_IRQE))
                dev->pcm_line = 0;

            {
                const uint8_t was = dev->pcm_ctrl;

                dev->initialised = 1;
                dev->pcm_ctrl    = (uint8_t) (val & ~PC98_86_CTL_IRQC);
                pc98_86_update_irq(dev);
                /* Playback started with the count on threshold - 1. */
                if ((val & PC98_86_CTL_RUN) && !(was & PC98_86_CTL_RUN) && (val & PC98_86_CTL_IRQE) &&
                    ((dev->count & PC98_86_FIFO_MASK) == pc98_86_thr_m1(dev)))
                    pc98_86_pcm_event(dev);
            }
            break;

        case 0xa46au:
            /*
             * One register, two meanings: with the interrupt-enable bit set
             * this is the FIFO level that triggers one, otherwise it is the
             * sample format.
             */
            if (dev->pcm_ctrl & PC98_86_CTL_IRQE)
                /* (v + 1) * 128 bytes (XAUTO2-XE10-PCMOVF.TXT IRQX S,
                 * XAUTO2-XE10-PCMK.TXT THR). */
                dev->irq_rate = ((uint32_t) val + 1u) * 128u;
            else
                dev->pcm_mode = val;
            break;

        case 0xa46cu:
            /*
             * No write waits or is refused, stopped or playing. The byte
             * count is 16 bits over the 32 KiB RAM: a byte past full
             * overwrites the oldest unplayed one, which then plays first,
             * and 65536 bytes wrap the count to empty. A466h bit 5 latches
             * from the first byte past full until a FIFO reset. Measured
             * on a C-bus PC-9801-86 board in a PC-9821Xe10 (MiSTer_PC9821
             * docs/probes/XAUTO2-XE10-PCMOVF.TXT, XAUTO2-XE10-PCMAUD.TXT).
             */
            if (dev->count & PC98_86_FIFO_SIZE)
                dev->fifo_ovf = 1;
            dev->fifo[dev->head] = val;
            dev->head            = (dev->head + 1u) & PC98_86_FIFO_MASK;
            dev->count           = (dev->count + 1u) & PC98_86_COUNT_MASK;
            /* A write landing on threshold - 1 while playing is an event
             * too (XAUTO2-XE10-PCMOVF.TXT IRQX L r0=B0); writes while
             * stopped are not (THR, XAUTO2-XE10-PCMK.TXT ACK). Policenauts' driver relies on
             * it: it clears the flag, refills, and polls bit 4. */
            if (((dev->count & PC98_86_FIFO_MASK) == pc98_86_thr_m1(dev)) && (dev->pcm_ctrl & PC98_86_CTL_IRQE) && (dev->pcm_ctrl & PC98_86_CTL_RUN))
                pc98_86_pcm_event(dev);
            break;

        case 0xa66eu:
            pc98_86_pcm_update(dev, (uint32_t) SOUND_CLOCK(dev->clock_pcm, sound_pos_global));
            dev->pcm_mute = (uint8_t) (val & 1u);
            break;

        default:
            break;
    }
}

static void
pc98_86_get_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    if (!dev->enabled) {
        memset(buffer, 0, (size_t) len * 2u * sizeof(*buffer));
        return;
    }
    pc98_opn_generate(dev->opn, buffer, len);
}

static void
pc98_86_get_pcm_buffer(int32_t *buffer, uint16_t len, void *priv)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    if (!dev->enabled) {
        memset(buffer, 0, (size_t) len * 2u * sizeof(*buffer));
        dev->pcm_buffer_pos = 0;
        return;
    }
    pc98_86_pcm_update(dev, len);

    const uint32_t frames = (len < SOUNDBUFLEN) ? len : SOUNDBUFLEN;
    for (uint32_t i = 0; i < frames; i++) {
        buffer[i * 2] += dev->pcm_buffer[i * 2];
        buffer[i * 2 + 1] += dev->pcm_buffer[i * 2 + 1];
    }
    dev->pcm_buffer_pos = 0;
}

/* ------------------------------------------------------------------ */
/* Device plumbing                                                     */
/* ------------------------------------------------------------------ */

static void
pc98_86_load_adpcm_rom(pc98_86_t *dev)
{
    char path[PC98_ROM_PATH_MAX];

    if (!pc98_rom_find_quiet(pc98_86_rom_adpcm, path, sizeof(path))) {
        pclog("[PC98] 86: ym2608_adpcm_rom.bin not found under any "
              "configured ROM directory - the OPNA's rhythm channels will "
              "be silent\n");
        return;
    }

    dev->adpcm_rom = (uint8_t *) malloc(PC98_86_ADPCM_ROM_SIZE);
    if (!dev->adpcm_rom)
        return;

    if (rom_load_linear(path, 0, PC98_86_ADPCM_ROM_SIZE, 0, dev->adpcm_rom)) {
        pc98_opn_set_adpcm_rom(dev->opn, dev->adpcm_rom,
                               PC98_86_ADPCM_ROM_SIZE);
    } else {
        free(dev->adpcm_rom);
        dev->adpcm_rom = NULL;
    }
}

static void
pc98_86_reset(void *priv)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    pc98_86_pcm_update(dev, (uint32_t) SOUND_CLOCK(dev->clock_pcm, sound_pos_global));
    pc98_opn_reset(dev->opn);

    /* A460h resets to OPN compatibility mode (three FM channels). */
    dev->opna_addr[0] = 0u;
    dev->opna_addr[1] = 0u;

    dev->head = dev->count = 0u;
    dev->fifo_ovf           = 0;
    /* The power-on state is not known. The probes found A468h 08h and
     * A46Ah B0h, but only after the BIOS and DOS had run. Bit 3 starts
     * clear here: set, it would swallow a driver's first reset pulse
     * (Dangel's NAX' trips on that). The threshold starts at 128, what
     * a register value of 0 gives; the register is write-only, so this is
     * not measured either. */
    dev->pcm_ctrl = dev->pcm_mode = 0u;
    dev->pcm_mute                 = 0x00u;
    dev->irq_rate                 = 128u;
    dev->dac_l = dev->dac_r = 0;
    dev->initialised        = 0;
    dev->id_mask            = 0u;
    dev->joy_select         = 0u;
    dev->joy_axis_state     = 0u;
    dev->joy_alias_addr     = 0u;
    dev->joy_alias_dir      = 0u;
    dev->joy_alias_select   = 0u;
    dev->fm_irq = dev->pcm_irq = dev->pcm_line = 0;
    memset(dev->atten, 0, sizeof(dev->atten));
    pc98_opn_set_output_gain(dev->opn, PC98_OPN_GAIN_UNITY);

    pc98_86_update_irq(dev);
    pc98_86_set_rate(dev, 0u);
}

void
pc98_86_set_internal_enabled(int enable)
{
    pc98_86_t *dev = pc98_86_internal;

    enable = enable ? 1 : 0;
    pc98_86_internal_enabled = enable;
    if (!dev || (dev->enabled == enable))
        return;

    dev->enabled = enable;
    if (enable) {
        pc98_86_reset(dev);
        return;
    }

    timer_stop(&dev->dac_timer);
    dev->fm_irq = dev->pcm_irq = dev->pcm_line = 0;
    dev->head = dev->count = 0u;
    dev->fifo_ovf = 0;
    dev->dac_l = dev->dac_r = 0;
    memset(dev->pcm_buffer, 0, sizeof(dev->pcm_buffer));
    dev->pcm_buffer_pos = 0;
    pc98_86_update_irq(dev);
}

static void *
pc98_86_init(const device_t *info)
{
    const int  onboard = info->local == PC98_86_ONBOARD;
    const int  enabled = onboard ? pc98_86_internal_enabled : 1;
    pc98_86_t *dev = (pc98_86_t *) calloc(1, sizeof(pc98_86_t));

    if (!dev)
        return NULL;
    dev->enabled = enabled;

    /* A-Mate onboard sound uses 188h and INT5. */
    dev->base    = (!onboard && device_get_config_int("base")) ? 0x0288u : 0x0188u;
    dev->irq_sel = onboard ? 0 : (device_get_config_int("irq") & 3);
    dev->irq     = pc98_86_int_irq[dev->irq_sel];
    dev->opn     = pc98_opn_create(PC98_OPN_YM2608, PC98_86_CLOCK, pc98_86_fm_irq,
                                   dev);
    if (!dev->opn) {
        free(dev);
        return NULL;
    }

    dev->src_fm = sound_source_add_stream(I_NORMAL, pc98_86_get_buffer, dev);
    sound_source_set_label(dev->src_fm, "FM");
    pc98_opn_set_clock(dev->opn, sound_source_get_pos_ptr(dev->src_fm));
    pc98_opn_set_ssg_gain(dev->opn, PC98_86_SSG_GAIN);
    pc98_opn_set_ssg_levels(dev->opn, pc98_86_ssg_levels);
    dev->src_pcm = sound_source_add_stream(I_NORMAL, pc98_86_get_pcm_buffer, dev);
    sound_source_set_label(dev->src_pcm, "PCM");
    dev->clock_pcm = sound_source_get_pos_ptr(dev->src_pcm);

    /* The FIFO is separate from the OPNA's ADPCM-B memory bus. A stock
     * -86 has no RAM on that bus; Chibi-oto adds it as a modification. */
    if (!onboard && !pc98_opn_set_adpcm_ram(dev->opn, device_get_config_int("adpcm_ram")))
        pclog("[PC98] 86: unable to allocate optional ADPCM-B memory\n");

    pc98_86_load_adpcm_rom(dev);
    if (onboard)
        pc98_86_internal = dev;

    dev->cd_line_in = device_get_config_int("cd_line_in");
    if (dev->cd_line_in)
        sound_set_cd_audio_filter(pc98_86_filter_cd_audio, dev);

    if (!onboard && device_get_config_int("rom")) {
        char bios_path[PC98_ROM_PATH_MAX];

        if (pc98_rom_find_quiet(pc98_86_rom_bios, bios_path,
                                sizeof(bios_path))) {
            dev->bios = (rom_t *) calloc(1, sizeof(rom_t));
            if (dev->bios)
                dev->has_rom = !rom_init(dev->bios, bios_path, PC98_86_ROM_ADDR,
                                         PC98_86_ROM_SIZE, PC98_86_ROM_SIZE - 1, 0,
                                         MEM_MAPPING_EXTERNAL);
            if (!dev->has_rom) {
                free(dev->bios);
                dev->bios = NULL;
            }
            if (dev->has_rom)
                pc98_log("[PC98] 86: %s mapped at CC000h\n", bios_path);
        }
        if (!dev->has_rom)
            pclog("[PC98] 86: no sound BIOS ROM found under any configured "
                  "ROM directory; the OPNA and the PCM engine still work, "
                  "the BIOS entry points do not\n");
    }

    /* OPNA: 188h, 18Ah, 18Ch, 18Eh. */
    io_sethandler(dev->base, 8, pc98_86_opna_in, NULL, NULL, pc98_86_opna_out,
                  NULL, NULL, dev);
    if (dev->base == 0x0288u)
        io_sethandler(0x0188u, 4, pc98_86_joystick_alias_in, NULL, NULL,
                      pc98_86_joystick_alias_out, NULL, NULL, dev);

    /* PCM engine.  A462h/A464h belong to the PC-9801-73's volume chip and
     * are deliberately left undecoded here. */
    io_sethandler(0xa460, 1, pc98_86_pcm_in, NULL, NULL, pc98_86_pcm_out, NULL,
                  NULL, dev);
    for (uint16_t p = 0xa466; p <= 0xa46c; p += 2)
        io_sethandler(p, 1, pc98_86_pcm_in, NULL, NULL, pc98_86_pcm_out, NULL,
                      NULL, dev);
    io_sethandler(0xa66e, 1, pc98_86_pcm_in, NULL, NULL, pc98_86_pcm_out, NULL,
                  NULL, dev);

    timer_add(&dev->dac_timer, pc98_86_dac_tick, dev, 0);

    pc98_86_reset(dev);

    pc98_log("[PC98] 86: YM2608 at %03Xh, IRQ %d%s\n", dev->base, dev->irq,
          dev->has_rom ? ", sound BIOS at CC000h" : "");
    return dev;
}

static void
pc98_86_close(void *priv)
{
    pc98_86_t *dev = (pc98_86_t *) priv;

    if (!dev)
        return;
    if (pc98_86_internal == dev) {
        pc98_86_internal         = NULL;
        pc98_86_internal_enabled = 1;
    }
    if (dev->cd_line_in)
        sound_set_cd_audio_filter(NULL, NULL);

    timer_disable(&dev->dac_timer);

    io_removehandler(dev->base, 8, pc98_86_opna_in, NULL, NULL,
                     pc98_86_opna_out, NULL, NULL, dev);
    if (dev->base == 0x0288u)
        io_removehandler(0x0188u, 4, pc98_86_joystick_alias_in, NULL, NULL,
                         pc98_86_joystick_alias_out, NULL, NULL, dev);
    io_removehandler(0xa460, 1, pc98_86_pcm_in, NULL, NULL, pc98_86_pcm_out,
                     NULL, NULL, dev);
    for (uint16_t p = 0xa466; p <= 0xa46c; p += 2)
        io_removehandler(p, 1, pc98_86_pcm_in, NULL, NULL, pc98_86_pcm_out,
                         NULL, NULL, dev);
    io_removehandler(0xa66e, 1, pc98_86_pcm_in, NULL, NULL, pc98_86_pcm_out,
                     NULL, NULL, dev);

    sound_source_remove(dev->src_fm);
    sound_source_remove(dev->src_pcm);
    pc98_opn_destroy(dev->opn);
    free(dev->adpcm_rom);
    if (dev->has_rom) {
        /* Registered mapping nodes remain in the memory subsystem until
         * its next reset. Keep the node alive, with no backing storage. */
        mem_mapping_disable(&dev->bios->mapping);
        mem_mapping_set_handler(&dev->bios->mapping, NULL, NULL, NULL, NULL, NULL, NULL);
        mem_mapping_set_exec(&dev->bios->mapping, NULL);
        mem_mapping_set_p(&dev->bios->mapping, NULL);
        free(dev->bios->rom);
        dev->bios->rom = NULL;
    }
    free(dev);
}

static int
pc98_86_available(void)
{
    return 1;
}

static const device_config_t pc98_86_config[] = {
    // clang-format off
    {
        .name           = "base",
        .description    = "Port base (SW1)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "188H", .value = 0 },
            { .description = "288H", .value = 1 },
            { .description = ""                 }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "irq",
        .description    = "Interrupt level (SW3/SW4)",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "INT5 (IRQ 12)",  .value = 0 },
            { .description = "INT6 (IRQ 13)",  .value = 1 },
            { .description = "INT41 (IRQ 10)", .value = 2 },
            { .description = "INT0 (IRQ 3)",   .value = 3 },
            { .description = ""                           }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "adpcm_ram",
        .description    = "Chibi-oto ADPCM memory (256 KiB)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "rom",
        .description    = "Sound BIOS at CC000H (SW2)",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "cd_line_in",
        .description    = "CD audio cabled to line-in",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

/* The A-Mates' CD drives are generally cabled to the line-in. */
static const device_config_t pc98_86_internal_config[] = {
    // clang-format off
    {
        .name           = "cd_line_in",
        .description    = "CD audio cabled to line-in",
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

const device_t pc98_86_device = {
    .name          = "NEC PC-9801-86",
    .internal_name = "pc9801_86",
    .flags         = DEVICE_CBUS,
    .local         = 0,
    .init          = pc98_86_init,
    .close         = pc98_86_close,
    .reset         = pc98_86_reset,
    .available     = pc98_86_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = pc98_86_config
};

const device_t pc98_86_internal_device = {
    .name          = "NEC PC-9821 (Yamaha YM2608)",
    .internal_name = "pc9821_sound",
    .flags         = DEVICE_ONBOARD | DEVICE_CBUS,
    .local         = PC98_86_ONBOARD,
    .init          = pc98_86_init,
    .close         = pc98_86_close,
    .reset         = pc98_86_reset,
    .config        = pc98_86_internal_config
};
